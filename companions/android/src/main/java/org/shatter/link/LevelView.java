package org.shatter.link;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.view.View;

/** A peak meter from -60 to 0 dBFS, with the console's -18 dBFS reference mark. */
final class LevelView extends View {
    private static final float FLOOR = -60, TARGET = -18, FALL = 24, HOLD_FALL = 12;
    private static final int TRACK = 0xff0d121b, MARK = 0xff8697af, CLIP = 0xffff979c, TEXT = 0xffb0bfd2;
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final String label;
    private final int color;
    private float level = FLOOR, hold = FLOOR;
    private long last, held;

    LevelView(Context context, String label, int color) {
        super(context);
        this.label = label;
        this.color = color;
        paint.setTextSize(12 * getResources().getDisplayMetrics().scaledDensity);
        paint.setFontFeatureSettings("tnum");
    }

    /** Takes the highest sample since the previous call, from 0 to 1. */
    void update(float peak, long now) {
        float seconds = last == 0 ? 0 : Math.min(1, (now - last) / 1000f);
        last = now;
        float db = peak <= 0 ? FLOOR : Math.max(FLOOR, (float)(20 * Math.log10(peak)));
        level = Math.max(db, level - FALL * seconds);
        if (db >= hold) { hold = db; held = now; }
        else if (now - held > 1000) hold = Math.max(level, hold - HOLD_FALL * seconds);
        setContentDescription(label + " level " + reading());
        invalidate();
    }

    void reset() {
        level = hold = FLOOR;
        last = held = 0;
        invalidate();
    }

    private String reading() { return hold <= FLOOR ? "silent" : Math.round(hold) + " dB"; }

    @Override protected void onMeasure(int width, int height) {
        setMeasuredDimension(MeasureSpec.getSize(width), Math.round(paint.getFontSpacing() * 1.5f));
    }

    @Override protected void onDraw(Canvas canvas) {
        float density = getResources().getDisplayMetrics().density;
        float text = paint.measureText("-60 dB") + 8 * density;
        float width = getWidth() - text, middle = getHeight() / 2f, half = 4 * density;
        bar(canvas, 0, width, middle, half, TRACK);
        if (level > FLOOR) bar(canvas, 0, at(level, width), middle, half, hold >= -0.1f ? CLIP : color);
        if (hold > FLOOR) bar(canvas, at(hold, width) - 2 * density, at(hold, width), middle, half, hold >= -0.1f ? CLIP : color);
        float mark = at(TARGET, width);
        bar(canvas, mark, mark + density, middle, half + 3 * density, MARK);
        paint.setColor(hold >= -0.1f ? CLIP : TEXT);
        paint.setTextAlign(Paint.Align.RIGHT);
        canvas.drawText(reading(), getWidth(), middle - (paint.ascent() + paint.descent()) / 2, paint);
    }

    private static float at(float db, float width) { return width * (db - FLOOR) / -FLOOR; }

    private void bar(Canvas canvas, float left, float right, float middle, float half, int fill) {
        paint.setColor(fill);
        canvas.drawRoundRect(Math.max(0, left), middle - half, right, middle + half, half, half, paint);
    }
}
