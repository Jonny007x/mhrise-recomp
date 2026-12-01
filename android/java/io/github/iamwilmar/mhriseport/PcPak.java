package io.github.iamwilmar.mhriseport;

import java.io.*;
import java.net.HttpURLConnection;
import java.net.URI;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.*;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

// PC mods packed for Fluffy Mod Manager (re_chunk_000.pak.patch_00y.pak and the like). A .pak keeps only a hash of
// each file's path, so the names come from the PC game's file list (RETool's, kept by the MonsterHunterRiseModding
// wiki), downloaded once into the data folder; files the mod adds are found by the paths its other files mention.
// What comes out is the natives/STM tree a loose version of the mod would have, which PcLooseMod converts as usual.
final class PcPak {
    static final String LIST = "mhrisePC.list";
    private static final String LIST_URL =
            "https://raw.githubusercontent.com/mhvuze/MonsterHunterRiseModding/main/files/mhrisePC.list";
    private static final String STM = "natives/STM/";
    // File versions of the PC game, for paths a mod's files mention without them
    private static final String[][] VERSIONS = {
        {"tex", "28"}, {"mesh", "2109148288"}, {"mdf2", "23"}, {"chain", "48"}, {"user", "2"}, {"pfb", "17"},
        {"rcol", "20"}, {"motlist", "528"}, {"efx", "2818730"}, {"scn", "20"}, {"clip", "43"}, {"uvs", "7"},
        {"jcns", "21"}, {"motfsm2", "43"},
    };
    private static final Pattern PATH = Pattern.compile("[A-Za-z0-9_\\-]+(?:/[A-Za-z0-9_\\- .]+)+\\.([A-Za-z0-9]+)");

    // A .pak whose files are neither the Switch game's nor any the PC game's list names: only the person adding it
    // knows which it is (a Switch mod that only adds files, or a PC one with new files only)
    static final class Unknown extends IOException {
        Unknown() {
            super("can't tell whether this .pak is for PC or Switch");
        }
    }

    // A .pak that isn't in a Switch mod's romfs folder: PC or Switch, isSwitch() tells
    static boolean isBare(String path) {
        String l = path.toLowerCase(Locale.ROOT);
        return l.endsWith(".pak") && !l.matches("(?:.*/)?romfs/[^/]+\\.pak");
    }

    // A Switch mod's .pak replaces files of the Switch game (natives/NSW paths); a PC one's paths match none of them
    static boolean isSwitch(File pak, File romfs) throws IOException {
        return !RisePak.find(romfs, new HashSet<>(RisePak.entries(pak).keySet())).isEmpty();
    }

    // The mod's files as natives/STM/<path> -> unpacked file.
    static Map<String, File> unpack(List<File> paks, File data, File work) throws IOException {
        Map<Long, RisePak.Entry> entries = new LinkedHashMap<>();
        for (File pak : paks)
            entries.putAll(RisePak.entries(pak));
        if (entries.isEmpty())
            throw new IOException("the .pak is empty");
        Map<Long, String> names = new HashMap<>();
        try (BufferedReader in = new BufferedReader(new InputStreamReader(
                new FileInputStream(list(data)), StandardCharsets.UTF_8), 1 << 16)) {
            for (String line; (line = in.readLine()) != null;) {
                line = line.trim();
                if (line.isEmpty())
                    continue;
                String path = line.regionMatches(true, 0, "natives/", 0, 8) ? line : STM + line;
                long key = RisePak.hash(path);
                if (entries.containsKey(key))
                    names.put(key, path);
            }
        }
        Map<Long, File> unpacked = new LinkedHashMap<>();
        for (Map.Entry<Long, RisePak.Entry> e : entries.entrySet()) {
            File out = new File(work, "pak-" + unpacked.size());
            e.getValue().extract(out);
            unpacked.put(e.getKey(), out);
        }
        if (names.size() < entries.size())
            for (File file : unpacked.values())
                for (String path : mentioned(file))
                    for (String candidate : candidates(path)) {
                        long key = RisePak.hash(candidate);
                        if (entries.containsKey(key))
                            names.putIfAbsent(key, candidate);
                    }
        if (names.isEmpty())
            throw new Unknown();
        int unknown = entries.size() - names.size();
        if (unknown > 0)
            throw new IOException(unknown + " of the .pak's " + entries.size() + " files have no known name (not in "
                    + "the PC game's file list). Its loose files (natives/STM) can be added instead");
        Map<String, File> files = new TreeMap<>();
        for (Map.Entry<Long, File> e : unpacked.entrySet()) {
            String path = names.get(e.getKey());
            files.put(STM + path.substring(STM.length()), e.getValue());
        }
        return files;
    }

    private static List<String> candidates(String path) {
        List<String> out = new ArrayList<>();
        String ext = path.substring(path.lastIndexOf('.') + 1).toLowerCase(Locale.ROOT);
        for (String[] v : VERSIONS)
            if (v[0].equals(ext)) {
                out.add(STM + path + "." + v[1]);
                if (ext.equals("tex"))
                    out.add(STM + "streaming/" + path + "." + v[1]);
            }
        return out;
    }

    // Resource paths a file mentions (RE Engine files keep them as UTF-16 strings)
    private static Set<String> mentioned(File file) throws IOException {
        Set<String> out = new LinkedHashSet<>();
        if (file.length() > (64 << 20))
            return out;
        byte[] b = Files.readAllBytes(file.toPath());
        StringBuilder s = new StringBuilder();
        for (int i = 0; i + 1 < b.length; i += 2) {
            int c = (b[i] & 0xff) | (b[i + 1] & 0xff) << 8;
            if (c >= 0x20 && c < 0x7f) {
                s.append((char) c);
                continue;
            }
            if (s.length() > 4) {
                Matcher m = PATH.matcher(s);
                while (m.find())
                    out.add(m.group());
            }
            s.setLength(0);
        }
        return out;
    }

    // The file list, fetched the first time a .pak mod is added. One put there by hand is used as it is.
    private static File list(File data) throws IOException {
        File list = new File(data, LIST);
        if (list.isFile() && list.length() > 0)
            return list;
        File part = new File(data, LIST + ".part");
        try {
            HttpURLConnection c = (HttpURLConnection) URI.create(LIST_URL).toURL().openConnection();
            c.setConnectTimeout(15000);
            c.setReadTimeout(30000);
            if (c.getResponseCode() != 200)
                throw new IOException("HTTP " + c.getResponseCode());
            try (InputStream in = c.getInputStream()) {
                Files.copy(in, part.toPath(), StandardCopyOption.REPLACE_EXISTING);
            } finally {
                c.disconnect();
            }
            Files.move(part.toPath(), list.toPath(), StandardCopyOption.REPLACE_EXISTING);
        } catch (IOException e) {
            part.delete();
            throw new IOException("couldn't download the PC game's file list, which .pak mods need (" + e.getMessage()
                    + "). With no internet, put " + LIST + " from the MonsterHunterRiseModding wiki in " + data);
        }
        return list;
    }
}
