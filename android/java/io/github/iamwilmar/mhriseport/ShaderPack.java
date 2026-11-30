package io.github.iamwilmar.mhriseport;

import android.content.ContentResolver;
import android.net.Uri;

import java.io.BufferedInputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

// The shader pack the warm-up reads (runtime/src/nnsdk/nvn/program.cpp, warmup_loop): <data>/rise_shaders.pack, the
// game's shaders as tools/rise_shader_pack.py takes them out of the game's own files. "RSPK", version 1 and the count,
// then per shader its print (8 bytes), stage (4: 5 is compute), code size (4), the 0x880-byte control section and the
// code. Settings → Memory and shaders adds one (the .pack, or a zip with it) or removes it.
final class ShaderPack {
    private ShaderPack() {}

    static final String NAME = "rise_shaders.pack", DONE = "spirv_warm.done";
    private static final int CONTROL = 0x880, WARM_MIN = 8 << 10;  // (as the warm-up: computes from 8 KB)

    static final class Info {
        int shaders, computes, warm;  // warm: the computes the warm-up builds
        long bytes;
    }

    // What a pack holds; null if it isn't a whole pack this runtime reads
    static Info read(File pack) {
        try (RandomAccessFile f = new RandomAccessFile(pack, "r")) {
            long length = f.length();
            byte[] head = new byte[16];
            if (length < 12) return null;
            f.readFully(head, 0, 12);
            ByteBuffer b = ByteBuffer.wrap(head).order(ByteOrder.LITTLE_ENDIAN);
            if (!new String(head, 0, 4, StandardCharsets.US_ASCII).equals("RSPK") || b.getInt(4) != 1) return null;
            long count = b.getInt(8) & 0xFFFFFFFFL;
            Info info = new Info();
            long at = 12;
            for (long k = 0; k < count; k++) {
                if (at + 16 > length) return null;
                f.seek(at);
                f.readFully(head);
                int stage = b.getInt(8);
                long size = b.getInt(12) & 0xFFFFFFFFL;
                at += 16 + CONTROL + size;
                if (stage < 0 || stage > 5 || at > length) return null;
                info.shaders++;
                if (stage == 5) {
                    info.computes++;
                    if (size >= WARM_MIN) info.warm++;
                }
            }
            info.bytes = length;
            return at == length ? info : null;
        } catch (IOException e) {
            return null;
        }
    }

    static Info installed(File data) {
        File pack = new File(data, NAME);
        return pack.isFile() ? read(pack) : null;
    }

    // How many of the pack's shaders earlier sessions already built
    static long done(File data) {
        return new File(data, DONE).length() / 8;
    }

    static String describe(Info i) {
        return String.format(Locale.ROOT, "%d shaders (%.0f MB), %d for the warm-up", i.shaders, i.bytes / 1048576.0, i.warm);
    }

    // The picked file (a .pack, or a zip with one in it) as <data>/rise_shaders.pack, once it reads as a whole pack.
    // The warm-up's progress starts over with a new pack: what it built stays in the SPIR-V cache either way.
    static String install(ContentResolver cr, Uri uri, File data) throws IOException {
        File temp = new File(data, NAME + ".import");
        try (InputStream raw = cr.openInputStream(uri)) {
            if (raw == null) throw new IOException("can't open the file");
            InputStream in = new BufferedInputStream(raw);
            in.mark(4);
            byte[] magic = new byte[4];
            int n = in.read(magic);
            in.reset();
            if (n == 4 && magic[0] == 'P' && magic[1] == 'K') {
                ZipInputStream zip = new ZipInputStream(in);
                ZipEntry e;
                while ((e = zip.getNextEntry()) != null && (e.isDirectory() || !e.getName().toLowerCase(Locale.ROOT).endsWith(".pack"))) {}
                if (e == null) throw new IOException("no .pack file in that zip");
                Files.copy(zip, temp.toPath(), StandardCopyOption.REPLACE_EXISTING);
            } else {
                Files.copy(in, temp.toPath(), StandardCopyOption.REPLACE_EXISTING);
            }
        }
        Info info = read(temp);
        if (info == null) {
            temp.delete();
            throw new IOException("not a shader pack (make one with tools/rise_shader_pack.py)");
        }
        if (info.warm == 0) {
            temp.delete();
            throw new IOException("that pack has no compute shaders to warm up");
        }
        Files.move(temp.toPath(), new File(data, NAME).toPath(), StandardCopyOption.REPLACE_EXISTING);
        new File(data, DONE).delete();
        return describe(info) + ". The warm-up starts a minute after the next start.";
    }

    static boolean remove(File data) {
        new File(data, DONE).delete();
        return new File(data, NAME).delete();
    }
}
