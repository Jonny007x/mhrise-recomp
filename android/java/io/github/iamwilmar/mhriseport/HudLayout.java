package io.github.iamwilmar.mhriseport;

// The HUD layout (Settings → Display → HUD layout): where each part of the game's HUD sits and how big it is. Kept in
// mhr.ini: hud_layout = 1 turns it on, and hud_move.<part> = "dx,dy,size" for each part moved, read by the renderer
// about once a second (runtime/src/nnsdk/nvn/hud_parts.h), so a change shows while the game runs.
//
// Offsets are in pixels of the game's 1920x1080 HUD canvas; the size is a percentage, about the part's corner.
final class HudLayout {
    static final int MAX_DX = 1920, MAX_DY = 1080;
    static final int MIN_SIZE = 30, MAX_SIZE = 200;

    // The parts, in the order of hud_parts.h's table (the keys must match)
    static final String[] KEYS = {"health", "gauges", "party", "monsters", "items", "quest", "map"};
    // Where each part shows on the canvas by default (x0, y0, x1, y1), for the editor's frames, and the point it is sized
    // about (hud_parts.h's anchors). The renderer's boxes are wider: they only have to hold each element's place.
    static final float[][] FRAMES = {
        {0, 0, 1250, 180}, {300, 95, 700, 175}, {20, 200, 340, 300}, {1640, 15, 1920, 160},
        {1360, 860, 1920, 1060}, {0, 395, 500, 450}, {0, 520, 450, 1062}};
    static final float[][] ANCHORS = {{0, 0}, {300, 95}, {0, 190}, {1920, 0}, {1920, 1080}, {0, 390}, {0, 1080}};

    static final class Part {
        final String key;
        int dx, dy, size = 100;

        Part(String key) {
            this.key = key;
        }

        boolean isDefault() {
            return dx == 0 && dy == 0 && size == 100;
        }
    }

    private final Ini ini;

    HudLayout(Ini ini) {
        this.ini = ini;
    }

    boolean enabled() {
        return ini.on("hud_layout");
    }

    void setEnabled(boolean on) {
        ini.setOn("hud_layout", on);
    }

    Part part(String key) {
        Part p = new Part(key);
        String text = ini.get("hud_move." + key);
        if (text == null) return p;
        String[] v = text.split(",");
        if (v.length != 3) return p;
        try {
            p.dx = clamp(Math.round(Float.parseFloat(v[0].trim())), -MAX_DX, MAX_DX);
            p.dy = clamp(Math.round(Float.parseFloat(v[1].trim())), -MAX_DY, MAX_DY);
            p.size = clamp(Math.round(Float.parseFloat(v[2].trim())), MIN_SIZE, MAX_SIZE);
        } catch (NumberFormatException ignored) {
            // (a hand-edited line that isn't numbers: the default)
        }
        return p;
    }

    void save(Part p) {
        ini.set("hud_move." + p.key, p.isDefault() ? null : p.dx + "," + p.dy + "," + p.size);
    }

    void resetAll() {
        for (String key : KEYS) ini.set("hud_move." + key, null);
    }

    private static int clamp(int v, int lo, int hi) {
        return Math.max(lo, Math.min(hi, v));
    }
}
