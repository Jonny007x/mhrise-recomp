package io.github.iamwilmar.mhriseport;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.os.SystemClock;
import android.view.MotionEvent;
import android.view.View;


// The HUD layout's editor (Settings → Display → HUD layout → Drag to edit): a frame over each part of the game's HUD,
// dragged with one finger and sized with two (or the − and + at the top). The game's HUD follows within a second, as
// the renderer reads mhr.ini; the frames follow the finger at once.
//
// The canvas is the game's 1920x1080 HUD, drawn in the game's picture on the screen: 16:9 in the middle by default, or
// the shape Settings → Display → Aspect ratio gives it.
final class HudEditor extends View {
    interface Host {
        void hudEditorClosed();
    }

    private static final long SAVE_EVERY_MS = 150;

    private final Host host;
    private final HudLayout layout;
    private final Ini ini;
    private final String[] names;
    private final String[] toolbar;
    private final HudLayout.Part[] parts = new HudLayout.Part[HudLayout.KEYS.length];
    private final Paint frame = new Paint(Paint.ANTI_ALIAS_FLAG), fill = new Paint(), text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF picture = new RectF(), box = new RectF();
    private final RectF[] buttons = new RectF[5];
    private int selected = -1;
    private float lastX, lastY, startSpan, startSize;
    private boolean pinching;
    private long savedAt;

    HudEditor(Context context, Ini ini, boolean chinese, Host host) {
        super(context);
        this.host = host;
        this.ini = ini;
        this.layout = new HudLayout(ini);
        layout.setEnabled(true);  // (editing it means wanting it)
        for (int i = 0; i < parts.length; i++) parts[i] = layout.part(HudLayout.KEYS[i]);
        names = chinese ? new String[] {"体力与耐力", "翔虫与弹药", "随从", "怪物图标", "道具栏", "任务目标", "小地图"}
                        : new String[] {"Health and stamina", "Wirebug and ammo", "Buddies", "Monster icons", "Item bar", "Quest target", "Minimap"};
        toolbar = chinese ? new String[] {"−", "+", "重置", "全部重置", "完成"} : new String[] {"−", "+", "Reset", "Reset all", "Done"};
        for (int i = 0; i < buttons.length; i++) buttons[i] = new RectF();
        float density = context.getResources().getDisplayMetrics().density;
        frame.setStyle(Paint.Style.STROKE);
        frame.setStrokeWidth(2 * density);
        text.setTextSize(14 * density);
        text.setColor(SettingsMenu.CREAM);
        text.setTextAlign(Paint.Align.CENTER);
    }

    // The game's picture on the screen, for the aspect ratio setting
    private void measurePicture() {
        float w = getWidth(), h = getHeight();
        float aspect = 16f / 9f;
        if (ini.on("aspect_stretch")) aspect = w / h;
        else if (ini.on("aspect_4_3")) aspect = 4f / 3f;
        else if (ini.on("aspect_21_9")) aspect = 21f / 9f;
        else if (ini.on("aspect_16_10")) aspect = 16f / 10f;
        float pw = Math.min(w, h * aspect), ph = pw / aspect;
        picture.set((w - pw) / 2, (h - ph) / 2, (w + pw) / 2, (h + ph) / 2);
    }

    private float sx() {
        return picture.width() / 1920f;
    }

    private float sy() {
        return picture.height() / 1080f;
    }

    // Where part i's frame is on the screen, with its placement
    private void frameOf(int i, RectF out) {
        float[] f = HudLayout.FRAMES[i], a = HudLayout.ANCHORS[i];
        HudLayout.Part p = parts[i];
        float k = p.size / 100f;
        float x0 = a[0] + (f[0] - a[0]) * k + p.dx, x1 = a[0] + (f[2] - a[0]) * k + p.dx;
        float y0 = a[1] + (f[1] - a[1]) * k + p.dy, y1 = a[1] + (f[3] - a[1]) * k + p.dy;
        out.set(picture.left + x0 * sx(), picture.top + y0 * sy(), picture.left + x1 * sx(), picture.top + y1 * sy());
    }

    @Override
    protected void onDraw(Canvas c) {
        measurePicture();
        for (int i = 0; i < parts.length; i++) {
            frameOf(i, box);
            boolean on = i == selected;
            fill.setColor(on ? 0x40E2B65C : 0x20F0E4C8);
            c.drawRect(box, fill);
            frame.setColor(on ? SettingsMenu.GOLD : 0xC0F0E4C8);
            c.drawRect(box, frame);
            c.drawText(names[i], box.centerX(), box.centerY() + text.getTextSize() / 3, text);
        }
        drawToolbar(c);
    }

    private void drawToolbar(Canvas c) {
        float density = getResources().getDisplayMetrics().density;
        float h = 40 * density, gap = 6 * density;
        float[] widths = {48, 48, 80, 100, 80};
        float total = gap * (widths.length - 1);
        for (float w : widths) total += w * density;
        float x = (getWidth() - total) / 2, y = 8 * density;
        for (int i = 0; i < buttons.length; i++) {
            buttons[i].set(x, y, x + widths[i] * density, y + h);
            boolean usable = i >= 3 || selected >= 0;
            fill.setColor(usable ? 0xF02C1614 : 0x902C1614);
            c.drawRoundRect(buttons[i], 6 * density, 6 * density, fill);
            frame.setColor(SettingsMenu.EDGE);
            c.drawRoundRect(buttons[i], 6 * density, 6 * density, frame);
            text.setAlpha(usable ? 255 : 110);
            c.drawText(toolbar[i], buttons[i].centerX(), buttons[i].centerY() + text.getTextSize() / 3, text);
            text.setAlpha(255);
            x += widths[i] * density + gap;
        }
        if (selected >= 0) {
            HudLayout.Part p = parts[selected];
            c.drawText(names[selected] + "  " + p.dx + ", " + p.dy + "  " + p.size + " %", getWidth() / 2f, y + h + 22 * density, text);
        }
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN: {
                float x = e.getX(), y = e.getY();
                for (int i = 0; i < buttons.length; i++)
                    if (buttons[i].contains(x, y)) {
                        press(i);
                        return true;
                    }
                selected = partAt(x, y);
                lastX = x;
                lastY = y;
                pinching = false;
                invalidate();
                return true;
            }
            case MotionEvent.ACTION_POINTER_DOWN:
                if (selected >= 0 && e.getPointerCount() == 2) {
                    pinching = true;
                    startSpan = span(e);
                    startSize = parts[selected].size;
                }
                return true;
            case MotionEvent.ACTION_MOVE:
                if (selected < 0) return true;
                HudLayout.Part p = parts[selected];
                if (pinching && e.getPointerCount() >= 2 && startSpan > 0) {
                    p.size = clamp(Math.round(startSize * span(e) / startSpan), HudLayout.MIN_SIZE, HudLayout.MAX_SIZE);
                } else if (!pinching) {
                    p.dx = clamp(p.dx + Math.round((e.getX() - lastX) / sx()), -HudLayout.MAX_DX, HudLayout.MAX_DX);
                    p.dy = clamp(p.dy + Math.round((e.getY() - lastY) / sy()), -HudLayout.MAX_DY, HudLayout.MAX_DY);
                    lastX = e.getX();
                    lastY = e.getY();
                }
                if (SystemClock.uptimeMillis() - savedAt >= SAVE_EVERY_MS) save(p);
                invalidate();
                return true;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL:
                if (selected >= 0) save(parts[selected]);
                pinching = false;
                return true;
            default:
                return true;
        }
    }

    private void press(int button) {
        if (button == 4) {
            host.hudEditorClosed();
            return;
        }
        if (button == 3) {
            layout.resetAll();
            for (int i = 0; i < parts.length; i++) parts[i] = layout.part(HudLayout.KEYS[i]);
        } else if (selected >= 0) {
            HudLayout.Part p = parts[selected];
            if (button == 0) p.size = clamp(p.size - 5, HudLayout.MIN_SIZE, HudLayout.MAX_SIZE);
            else if (button == 1) p.size = clamp(p.size + 5, HudLayout.MIN_SIZE, HudLayout.MAX_SIZE);
            else p.dx = p.dy = 0;
            if (button == 2) p.size = 100;
            save(p);
        }
        invalidate();
    }

    // The topmost frame under the finger (the smaller parts are later in the list than the one they sit in)
    private int partAt(float x, float y) {
        for (int i = parts.length - 1; i >= 0; i--) {
            frameOf(i, box);
            if (box.contains(x, y)) return i;
        }
        return -1;
    }

    private void save(HudLayout.Part p) {
        layout.save(p);
        savedAt = SystemClock.uptimeMillis();
    }

    private static float span(MotionEvent e) {
        float dx = e.getX(0) - e.getX(1), dy = e.getY(0) - e.getY(1);
        return (float) Math.hypot(dx, dy);
    }

    private static int clamp(int v, int lo, int hi) {
        return Math.max(lo, Math.min(hi, v));
    }
}
