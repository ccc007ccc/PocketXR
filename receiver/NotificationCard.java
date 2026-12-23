// SPDX-License-Identifier: GPL-3.0-or-later
package org.meumeu.wivrn;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.PorterDuff;
import android.graphics.PorterDuffColorFilter;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.graphics.text.LineBreaker;
import android.text.Layout;
import android.text.StaticLayout;
import android.text.TextPaint;
import android.text.TextUtils;
import android.util.Base64;

import java.io.ByteArrayOutputStream;
import java.nio.charset.StandardCharsets;

/** Render once on the headset, using Android font fallback and line breaking. */
final class NotificationCard {
    private static final int WIDTH = 640, LEFT = 106, TEXT_WIDTH = WIDTH - LEFT - 28;

    private static StaticLayout lines(String text, boolean heading) {
        TextPaint style = new TextPaint(Paint.ANTI_ALIAS_FLAG | Paint.SUBPIXEL_TEXT_FLAG);
        style.setColor(heading ? Color.WHITE : 0xffc6d4e6);
        style.setTextSize(heading ? 30 : 25);
        style.setTypeface(Typeface.create(heading ? "sans-serif-medium" : "sans-serif", Typeface.NORMAL));
        return StaticLayout.Builder.obtain(text, 0, text.length(), style, TEXT_WIDTH)
                .setAlignment(Layout.Alignment.ALIGN_NORMAL).setIncludePad(false)
                .setEllipsize(TextUtils.TruncateAt.END).setMaxLines(heading ? 1 : 2)
                .setBreakStrategy(LineBreaker.BREAK_STRATEGY_SIMPLE).build();
    }

    private static Bitmap icon(String text) {
        if (text.isEmpty() || text.length() > 24576) return null;
        try {
            byte[] png = Base64.decode(text, Base64.URL_SAFE | Base64.NO_WRAP | Base64.NO_PADDING);
            BitmapFactory.Options options = new BitmapFactory.Options();
            options.inJustDecodeBounds = true;
            BitmapFactory.decodeByteArray(png, 0, png.length, options);
            if (options.outWidth != 64 || options.outHeight != 64 || !"image/png".equals(options.outMimeType)) return null;
            return BitmapFactory.decodeByteArray(png, 0, png.length);
        } catch (IllegalArgumentException ignored) {
            return null;
        }
    }

    static byte[] render(byte[] payload) {
        String[] fields = new String(payload, StandardCharsets.UTF_8).split("\t", -1);
        if (fields.length != 5 || !"PXN1".equals(fields[0]) || fields[2].isEmpty()) return null;
        StaticLayout title = lines(fields[2], true);
        StaticLayout body = fields[3].isEmpty() ? null : lines(fields[3], false);
        int textHeight = title.getHeight() + (body == null ? 0 : 6 + body.getHeight());
        int height = Math.max(108, textHeight + 42);
        Bitmap card = Bitmap.createBitmap(WIDTH, height, Bitmap.Config.ARGB_8888);
        Canvas canvas = new Canvas(card);
        Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
        RectF bounds = new RectF(1, 1, WIDTH - 1, height - 1);
        paint.setShader(new LinearGradient(0, 0, WIDTH, height, 0xfa192d41, 0xfa101627, Shader.TileMode.CLAMP));
        canvas.drawRoundRect(bounds, 28, 28, paint);
        paint.setShader(null);
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(2);
        paint.setColor(0x5e95cde3);
        canvas.drawRoundRect(bounds, 28, 28, paint);
        paint.setStyle(Paint.Style.FILL);
        float y = height / 2f;
        paint.setColor(0xff244858);
        canvas.drawRoundRect(23, y - 32, 87, y + 32, 19, 19, paint);
        Bitmap icon = icon(fields[4]);
        if (icon != null) {
            paint.setColorFilter(new PorterDuffColorFilter(0xff8ff4e5, PorterDuff.Mode.SRC_IN));
            canvas.drawBitmap(icon, null, new RectF(35, y - 20, 75, y + 20), paint);
            icon.recycle();
        } else {
            paint.setColor(0xff8ff4e5);
            canvas.drawRoundRect(37, y - 15, 73, y + 10, 8, 8, paint);
            canvas.drawCircle(44, y + 11, 4, paint);
            paint.setColor(0xff244858);
            for (int x = 46; x <= 64; x += 9) canvas.drawCircle(x, y - 2, 2.4f, paint);
        }
        canvas.translate(LEFT, (height - textHeight) / 2f);
        title.draw(canvas);
        if (body != null) {
            canvas.translate(0, title.getHeight() + 6);
            body.draw(canvas);
        }
        ByteArrayOutputStream png = new ByteArrayOutputStream();
        boolean ok = card.compress(Bitmap.CompressFormat.PNG, 100, png);
        card.recycle();
        return ok ? png.toByteArray() : null;
    }
}
