package io.github.iamwilmar.mhriseport;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.TreeSet;

// The HUD layout (Settings → Display → HUD layout): where each on-screen element sits and how big it is. It is kept in
// mhr.ini (hud_layout = 1, and hud_part.<Element> = "x,y,size" for each element moved), which the game's loader
// re-reads about once a second while it runs, so a change shows without a restart. The loader lists the elements it
// finds in hud_elements.txt next to mhr.ini; that list is what the settings screen offers.
//
// An element's offset is in pixels of the game's 1920x1080 layout and its size is a percentage (100 = as the game draws it).
final class HudLayout {
    static final int MAX_OFFSET = 960;
    static final int MIN_SIZE = 50, MAX_SIZE = 150;
    private static final String PART = "hud_part.";

    static final class Element {
        final String name;  // as the game names its type, without the namespace: GuiHudPlayerInfo
        int x, y, size = 100;

        Element(String name) {
            this.name = name;
        }

        boolean isDefault() {
            return x == 0 && y == 0 && size == 100;
        }

        // "GuiHudPlayerInfo" -> "Hud Player Info"
        String label() {
            String text = name.startsWith("Gui") ? name.substring(3) : name;
            return text.replaceAll("(?<=[a-z0-9])(?=[A-Z])", " ");
        }
    }

    private final Ini ini;
    private final File folder;

    HudLayout(Ini ini, File folder) {
        this.ini = ini;
        this.folder = folder;
    }

    boolean enabled() {
        return ini.on("hud_layout");
    }

    void setEnabled(boolean on) {
        ini.setOn("hud_layout", on);
    }

    // The elements the game has shown so far, each with its saved placement
    List<Element> elements() {
        List<Element> out = new ArrayList<>();
        for (String name : seen()) {
            Element e = new Element(name);
            parse(ini.get(PART + name), e);
            out.add(e);
        }
        out.sort((a, b) -> a.label().compareToIgnoreCase(b.label()));
        return out;
    }

    void save(Element e) {
        ini.set(PART + e.name, e.isDefault() ? null : e.x + "," + e.y + "," + e.size);
    }

    void resetAll() {
        for (String name : seen()) ini.set(PART + name, null);
    }

    private static void parse(String text, Element e) {
        if (text == null) return;
        String[] parts = text.split(",");
        if (parts.length != 3) return;
        try {
            e.x = clamp(Integer.parseInt(parts[0].trim()), -MAX_OFFSET, MAX_OFFSET);
            e.y = clamp(Integer.parseInt(parts[1].trim()), -MAX_OFFSET, MAX_OFFSET);
            e.size = clamp(Integer.parseInt(parts[2].trim()), MIN_SIZE, MAX_SIZE);
        } catch (NumberFormatException ignored) {
            // (a hand-edited line that isn't numbers: the default)
        }
    }

    private TreeSet<String> seen() {
        TreeSet<String> names = new TreeSet<>();
        if (folder == null) return names;
        File list = new File(folder, "hud_elements.txt");
        if (!list.isFile()) return names;
        try (BufferedReader in = new BufferedReader(new InputStreamReader(new FileInputStream(list), StandardCharsets.UTF_8))) {
            for (String line; (line = in.readLine()) != null; ) {
                line = line.trim();
                if (!line.isEmpty()) names.add(line);
            }
        } catch (IOException e) {
            System.err.println("[hud] couldn't read the element list: " + e);
        }
        return names;
    }

    private static int clamp(int v, int lo, int hi) {
        return Math.max(lo, Math.min(hi, v));
    }
}
