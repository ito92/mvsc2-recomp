package com.mvc2recomp.game;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.util.SparseIntArray;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;

import org.libsdl.app.SDLActivity;

/**
 * On-screen controls over the game, for phones and tablets. The left half is an 8-way D-pad that centres where the
 * thumb lands; the right side has the Xbox face buttons in two rows (X Y LT over A B RT, the arcade's punch row over
 * its kick row), White and Black above them, and Start and Back at the top centre. Each press is the game's keyboard
 * key for that button (src/mvc2_keymap.h), sent through SDL as a key event, so the game reads it like a keyboard.
 * The overlay hides while a real controller is used and comes back on the next touch. A thumb can slide from one
 * button to the next without lifting.
 */
public class TouchControls extends View {
    private static final class Button {
        final String label; final int key; final int color; final boolean small;
        float x, y, r;
        boolean down;
        Button(String label, int key, int color, boolean small) {
            this.label = label; this.key = key; this.color = color; this.small = small;
        }
        boolean hit(float px, float py, float slop) {
            float dx = px - x, dy = py - y;
            return dx * dx + dy * dy <= (r + slop) * (r + slop);
        }
    }

    private final Button[] buttons = {
        new Button("X", KeyEvent.KEYCODE_C, 0xFF3A7BE8, false),
        new Button("Y", KeyEvent.KEYCODE_V, 0xFFE8C53A, false),
        new Button("LT", KeyEvent.KEYCODE_1, 0xFF9AA1B2, false),
        new Button("A", KeyEvent.KEYCODE_Z, 0xFF3FB950, false),
        new Button("B", KeyEvent.KEYCODE_X, 0xFFE8433A, false),
        new Button("RT", KeyEvent.KEYCODE_3, 0xFF9AA1B2, false),
        new Button("W", KeyEvent.KEYCODE_Q, 0xFFF0F0F0, true),
        new Button("BK", KeyEvent.KEYCODE_E, 0xFF303030, true),
        new Button("START", KeyEvent.KEYCODE_ENTER, 0xFF9AA1B2, true),
        new Button("BACK", KeyEvent.KEYCODE_DEL, 0xFF9AA1B2, true),
    };

    private static final int[] DPAD_KEYS = {
        KeyEvent.KEYCODE_DPAD_UP, KeyEvent.KEYCODE_DPAD_DOWN, KeyEvent.KEYCODE_DPAD_LEFT, KeyEvent.KEYCODE_DPAD_RIGHT };

    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint ring = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);

    private final SparseIntArray pointerButton = new SparseIntArray();   /* pointer id -> button index */
    private int padPointer = -1;
    private float padX, padY, knobX, knobY, padRadius;
    private final boolean[] dirDown = new boolean[4];
    private boolean active = true;

    public TouchControls(Context context) {
        super(context);
        ring.setStyle(Paint.Style.STROKE);
        text.setTextAlign(Paint.Align.CENTER);
        text.setTypeface(Typeface.DEFAULT_BOLD);
        text.setColor(0xFFFFFFFF);
    }

    /** Hidden while a physical controller is used; shown again by touching the screen. */
    public void setActive(boolean on) {
        if (active == on) return;
        active = on;
        if (!on) releaseAll();
        invalidate();
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        final float u = Math.min(w, h);
        final float big = u * 0.08f, gap = big * 2.3f;
        final float margin = big * 1.5f;                     /* off the rounded corners and edge gestures */
        final float bx = w - margin - gap * 2, by = h - margin;
        padRadius = u * 0.16f;
        for (int i = 0; i < 6; i++) {
            Button b = buttons[i];
            b.r = big;
            b.x = bx + (i % 3) * gap;
            b.y = by - (i < 3 ? gap : 0);
        }
        buttons[6].r = buttons[7].r = big * 0.7f;
        buttons[6].x = bx + gap * 0.5f; buttons[7].x = bx + gap * 1.5f;
        buttons[6].y = buttons[7].y = by - gap * 1.85f;
        buttons[8].r = buttons[9].r = u * 0.05f;
        buttons[8].x = w * 0.5f + u * 0.09f; buttons[9].x = w * 0.5f - u * 0.09f;
        buttons[8].y = buttons[9].y = u * 0.07f;
        text.setTextSize(big * 0.55f);
    }

    @Override
    protected void onDraw(Canvas c) {
        if (!active) return;
        ring.setStrokeWidth(Math.max(2f, padRadius * 0.03f));
        if (padPointer >= 0) {
            ring.setColor(0x80FFFFFF);
            c.drawCircle(padX, padY, padRadius, ring);
            fill.setColor(0x80FFFFFF);
            c.drawCircle(knobX, knobY, padRadius * 0.38f, fill);
        } else {
            ring.setColor(0x40FFFFFF);
            c.drawCircle(getWidth() * 0.16f, getHeight() * 0.68f, padRadius, ring);
        }
        for (Button b : buttons) {
            fill.setColor((b.color & 0x00FFFFFF) | (b.down ? 0xC0000000 : 0x60000000));
            c.drawCircle(b.x, b.y, b.r, fill);
            ring.setColor(b.down ? 0xFFFFFFFF : 0x90FFFFFF);
            c.drawCircle(b.x, b.y, b.r, ring);
            float size = text.getTextSize();
            if (b.small) text.setTextSize(b.r * (b.label.length() > 2 ? 0.45f : 0.7f));
            c.drawText(b.label, b.x, b.y + text.getTextSize() * 0.35f, text);
            text.setTextSize(size);
        }
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        if (!active) { setActive(true); }
        final int action = e.getActionMasked();
        final int idx = e.getActionIndex();
        final int id = e.getPointerId(idx);
        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN: {
                float x = e.getX(idx), y = e.getY(idx);
                int b = buttonAt(x, y, 0);
                if (b >= 0) { pointerButton.put(id, b); press(b, true); }
                else if (x < getWidth() * 0.5f && padPointer < 0) {
                    padPointer = id; padX = knobX = x; padY = knobY = y;
                    updatePad(x, y);
                }
                break;
            }
            case MotionEvent.ACTION_MOVE:
                for (int i = 0; i < e.getPointerCount(); i++) {
                    int pid = e.getPointerId(i);
                    float x = e.getX(i), y = e.getY(i);
                    if (pid == padPointer) { updatePad(x, y); continue; }
                    int was = pointerButton.get(pid, -1);
                    if (was < 0) continue;
                    if (buttons[was].hit(x, y, buttons[was].r * 0.25f)) continue;
                    int now = buttonAt(x, y, 0);
                    if (now >= 0 && now != was && !buttons[now].small && !buttons[was].small) {
                        press(was, false); press(now, true); pointerButton.put(pid, now);
                    }
                }
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
            case MotionEvent.ACTION_CANCEL:
                if (action == MotionEvent.ACTION_CANCEL) { releaseAll(); break; }
                if (id == padPointer) { padPointer = -1; setDirs(false, false, false, false); }
                int b = pointerButton.get(id, -1);
                if (b >= 0) { press(b, false); pointerButton.delete(id); }
                break;
        }
        invalidate();
        return true;
    }

    private int buttonAt(float x, float y, float slop) {
        for (int i = 0; i < buttons.length; i++) if (buttons[i].hit(x, y, slop + buttons[i].r * 0.15f)) return i;
        return -1;
    }

    private void press(int i, boolean down) {
        Button b = buttons[i];
        if (b.down == down) return;
        b.down = down;
        if (down) SDLActivity.onNativeKeyDown(b.key); else SDLActivity.onNativeKeyUp(b.key);
    }

    /** 8 directions: the knob's angle, with a dead zone in the middle. */
    private void updatePad(float x, float y) {
        float dx = x - padX, dy = y - padY;
        float d = (float) Math.sqrt(dx * dx + dy * dy);
        if (d > padRadius) { knobX = padX + dx / d * padRadius; knobY = padY + dy / d * padRadius; }
        else { knobX = x; knobY = y; }
        if (d < padRadius * 0.25f) { setDirs(false, false, false, false); return; }
        double a = Math.toDegrees(Math.atan2(-dy, dx));     /* 0 = right, 90 = up */
        if (a < 0) a += 360;
        int sector = (int) Math.round(a / 45.0) % 8;        /* 0 R, 1 UR, 2 U, 3 UL, 4 L, 5 DL, 6 D, 7 DR */
        boolean up = sector == 1 || sector == 2 || sector == 3;
        boolean down = sector == 5 || sector == 6 || sector == 7;
        boolean left = sector == 3 || sector == 4 || sector == 5;
        boolean right = sector == 7 || sector == 0 || sector == 1;
        setDirs(up, down, left, right);
    }

    private void setDirs(boolean up, boolean down, boolean left, boolean right) {
        boolean[] want = { up, down, left, right };
        for (int i = 0; i < 4; i++) {
            if (want[i] == dirDown[i]) continue;
            dirDown[i] = want[i];
            if (want[i]) SDLActivity.onNativeKeyDown(DPAD_KEYS[i]); else SDLActivity.onNativeKeyUp(DPAD_KEYS[i]);
        }
    }

    private void releaseAll() {
        for (int i = 0; i < buttons.length; i++) press(i, false);
        pointerButton.clear();
        padPointer = -1;
        setDirs(false, false, false, false);
    }
}
