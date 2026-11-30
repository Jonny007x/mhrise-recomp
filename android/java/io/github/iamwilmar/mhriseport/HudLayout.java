package io.github.iamwilmar.mhriseport;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

// The HUD layout (Settings → Display → HUD layout): pieces of the game's interface the player moved and sized, kept in
// mhr.ini as hud_piece.N = "x0,y0,x1,y1,dx,dy,width,height|ax:ay ax:ay ..." and read by the renderer
// (runtime/src/nnsdk/nvn/hud_parts.h says what a piece is). While the editor is open (hud_editing = 1) the renderer
// writes the pieces it is drawing to hud_pieces.txt, which is what the editor puts its frames on.
//
// Everything is in pixels of the game's 1920x1080 interface canvas; width and height are percentages, about the piece's
// middle (a layout from before they were apart has one size: the width, and the height the same).
final class HudLayout {
    static final int MAX_PIECES = 48, MAX_ANCHORS = 64;
    static final int MIN_SIZE = 30, MAX_SIZE = 300;
    private static final float ANCHOR_SLACK = 1.5f;

    static final class Piece {
        int slot = -1;  // its hud_piece number, -1 while it is only on the screen
        float x0, y0, x1, y1;
        final List<float[]> anchors = new ArrayList<>();
        int dx, dy, width = 100, height = 100;

        boolean isDefault() {
            return dx == 0 && dy == 0 && width == 100 && height == 100;
        }

        // Both sizes by the same factor, so the piece keeps the shape it was given
        void resize(float factor, int startWidth, int startHeight) {
            width = Math.max(MIN_SIZE, Math.min(MAX_SIZE, Math.round(startWidth * factor)));
            height = Math.max(MIN_SIZE, Math.min(MAX_SIZE, Math.round(startHeight * factor)));
        }

        boolean shares(Piece other) {
            for (float[] a : anchors)
                for (float[] b : other.anchors)
                    if (Math.abs(a[0] - b[0]) <= ANCHOR_SLACK && Math.abs(a[1] - b[1]) <= ANCHOR_SLACK) return true;
            return false;
        }

        // Its box with its placement: x0, y0, x1, y1
        float[] placed() {
            float kx = width / 100f, ky = height / 100f, cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
            return new float[] {cx + (x0 - cx) * kx + dx, cy + (y0 - cy) * ky + dy, cx + (x1 - cx) * kx + dx, cy + (y1 - cy) * ky + dy};
        }
    }

    private final Ini ini;
    private final File folder;
    float canvasWidth = 1920;  // the interface's canvas, as the renderer last said: wider when the game lays it out wide
    float squeeze = -1;        // how much the renderer narrows the interface now (-1: it didn't say)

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

    void setEditing(boolean on) {
        ini.setOn("hud_editing", on);
        if (!on && folder != null) new File(folder, "hud_pieces.txt").delete();
    }

    // The pieces on the screen now, each with its saved placement if it has one
    List<Piece> onScreen() {
        List<Piece> saved = saved();
        List<Piece> out = new ArrayList<>();
        if (folder == null) return out;
        File list = new File(folder, "hud_pieces.txt");
        if (!list.isFile()) return out;
        try (BufferedReader in = new BufferedReader(new InputStreamReader(new FileInputStream(list), StandardCharsets.UTF_8))) {
            for (String line; (line = in.readLine()) != null; ) {
                if (line.startsWith("squeeze ")) {
                    try {
                        squeeze = Float.parseFloat(line.substring(8).trim());
                    } catch (NumberFormatException ignored) {
                        // (keep the last one)
                    }
                    continue;
                }
                if (line.startsWith("canvas ")) {
                    try {
                        canvasWidth = Float.parseFloat(line.substring(7).trim());
                    } catch (NumberFormatException ignored) {
                        // (keep the last one)
                    }
                    continue;
                }
                Piece p = parse(line.replace(' ', ',').replaceFirst(",*\\|,*", "|"), false);
                if (p == null) continue;
                for (Piece s : saved)
                    if (s.shares(p)) {
                        s.x0 = Math.min(s.x0, p.x0); s.y0 = Math.min(s.y0, p.y0);  // (what the piece shows now, too)
                        s.x1 = Math.max(s.x1, p.x1); s.y1 = Math.max(s.y1, p.y1);
                        p = s;
                        break;
                    }
                if (!out.contains(p)) out.add(p);
            }
        } catch (IOException e) {
            System.err.println("[hud] couldn't read the pieces: " + e);
        }
        return out;
    }

    void save(Piece p, Piece discovered) {
        if (p.slot < 0) {
            List<Piece> saved = saved();
            boolean[] used = new boolean[MAX_PIECES];
            for (Piece s : saved) used[s.slot] = true;
            for (int i = 0; i < MAX_PIECES && p.slot < 0; i++) if (!used[i]) p.slot = i;
            if (p.slot < 0) return;  // (all the slots used)
        }
        if (discovered != null && discovered != p)
            for (float[] a : discovered.anchors) if (p.anchors.size() < MAX_ANCHORS && !has(p, a)) p.anchors.add(a);
        if (p.isDefault()) {
            ini.set("hud_piece." + p.slot, null);
            p.slot = -1;
            return;
        }
        StringBuilder b = new StringBuilder(
                String.format(Locale.ROOT, "%.1f,%.1f,%.1f,%.1f,%d,%d,%d,%d|", p.x0, p.y0, p.x1, p.y1, p.dx, p.dy, p.width, p.height));
        for (float[] a : p.anchors) b.append(String.format(Locale.ROOT, " %.1f:%.1f", a[0], a[1]));
        ini.set("hud_piece." + p.slot, b.toString());
    }

    void reset(Piece p) {
        if (p.slot >= 0) ini.set("hud_piece." + p.slot, null);
        p.slot = -1;
        p.dx = p.dy = 0;
        p.width = p.height = 100;
    }

    void resetAll() {
        for (int i = 0; i < MAX_PIECES; i++) if (ini.get("hud_piece." + i) != null) ini.set("hud_piece." + i, null);
    }

    private List<Piece> saved() {
        List<Piece> out = new ArrayList<>();
        for (int i = 0; i < MAX_PIECES; i++) {
            String text = ini.get("hud_piece." + i);
            Piece p = text == null ? null : parse(text, true);
            if (p == null) continue;
            p.slot = i;
            out.add(p);
        }
        return out;
    }

    private static boolean has(Piece p, float[] a) {
        for (float[] b : p.anchors) if (Math.abs(a[0] - b[0]) <= ANCHOR_SLACK && Math.abs(a[1] - b[1]) <= ANCHOR_SLACK) return true;
        return false;
    }

    // "x0,y0,x1,y1[,dx,dy,width[,height]]|ax:ay ax:ay"
    private static Piece parse(String text, boolean withPlacement) {
        int bar = text.indexOf('|');
        if (bar < 0) return null;
        String[] head = text.substring(0, bar).split(",");
        if (head.length < (withPlacement ? 7 : 4)) return null;
        try {
            Piece p = new Piece();
            p.x0 = Float.parseFloat(head[0]);
            p.y0 = Float.parseFloat(head[1]);
            p.x1 = Float.parseFloat(head[2]);
            p.y1 = Float.parseFloat(head[3]);
            if (withPlacement) {
                p.dx = Math.round(Float.parseFloat(head[4]));
                p.dy = Math.round(Float.parseFloat(head[5]));
                p.width = Math.max(MIN_SIZE, Math.min(MAX_SIZE, Math.round(Float.parseFloat(head[6]))));
                p.height = head.length > 7 ? Math.max(MIN_SIZE, Math.min(MAX_SIZE, Math.round(Float.parseFloat(head[7])))) : p.width;
            }
            for (String a : text.substring(bar + 1).trim().split("[ ,]+")) {
                int colon = a.indexOf(':');
                if (colon <= 0) continue;
                p.anchors.add(new float[] {Float.parseFloat(a.substring(0, colon)), Float.parseFloat(a.substring(colon + 1))});
            }
            return p.anchors.isEmpty() ? null : p;
        } catch (NumberFormatException e) {
            return null;
        }
    }
}
