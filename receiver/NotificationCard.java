// SPDX-License-Identifier: GPL-3.0-or-later
package org.meumeu.wivrn;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Paint;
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

/** Render the foreground once. The headset fragment shader samples the game separately. */
final class NotificationCard {
    private static final int WIDTH = 640, RADIUS = 26;
    // Keep both sides clear of the bevel even at the maximum corner radius.
    private static final int INSET = 36, ICON_LEFT = 32, ICON_SIZE = 64, ICON_GAP = 18;

    private static StaticLayout lines(String text, boolean heading, int width) {
        TextPaint style = new TextPaint(Paint.ANTI_ALIAS_FLAG | Paint.SUBPIXEL_TEXT_FLAG);
        style.setColor(heading ? Color.WHITE : 0xffe2edf9);
        style.setShadowLayer(3, 0, 1, 0xaa061322);
        style.setTextSize(heading ? 30 : 25);
        style.setTypeface(Typeface.create(heading ? "sans-serif-medium" : "sans-serif", Typeface.NORMAL));
        return StaticLayout.Builder.obtain(text, 0, text.length(), style, width)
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

    private static void drawIcon(Canvas canvas, Paint paint, float y, String data) {
        Bitmap image = icon(data);
        if (image != null) {
            // Preserve the original RGB and alpha, including adaptive launcher icons.
            canvas.drawBitmap(image, ICON_LEFT, y - ICON_SIZE / 2f, paint);
            image.recycle();
            return;
        }
        canvas.save();
        canvas.translate(ICON_LEFT, y);
        paint.setColor(0xff8ff4e5);
        canvas.drawRoundRect(10, -18, 54, 13, 9, 9, paint);
        canvas.drawCircle(19, 14, 5, paint);
        paint.setColor(0xff193548);
        for (int x = 21; x <= 43; x += 11) canvas.drawCircle(x, -2, 3, paint);
        canvas.restore();
    }

    static byte[] render(byte[] payload) {
        String[] fields = new String(payload, StandardCharsets.UTF_8).split("\t", -1);
        boolean material = "PXN3".equals(fields[0]);
        boolean styled = material || "PXN2".equals(fields[0]);
        if (styled) {
            if (fields.length != (material ? 11 : 10)) return null;
        } else if (fields.length != 5 || !"PXN1".equals(fields[0])) return null;
        if (fields[2].isEmpty()) return null;
        int opacity;
        try {
            opacity = styled ? Integer.parseInt(fields[6]) : 19;
        } catch (NumberFormatException invalid) {
            return null;
        }
        if (opacity < 10 || opacity > 100) return null;
        boolean showIcon = !styled || "1".equals(fields[9]);
        int left = showIcon ? ICON_LEFT + ICON_SIZE + ICON_GAP : INSET;
        int textWidth = WIDTH - left - INSET;
        StaticLayout title = lines(fields[2], true, textWidth);
        StaticLayout body = fields[3].isEmpty() ? null : lines(fields[3], false, textWidth);
        int textHeight = title.getHeight() + (body == null ? 0 : 5 + body.getHeight());
        int height = Math.max(showIcon ? 100 : 74, textHeight + 36);
        Bitmap card = Bitmap.createBitmap(WIDTH, height, Bitmap.Config.ARGB_8888);
        Canvas canvas = new Canvas(card);
        Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
        // With glass enabled the per-eye shader supplies the entire material,
        // including tint and outline. The quad carries only sharp content.
        if (opacity == 100 || (styled && "0".equals(fields[7]))) {
            RectF bounds = new RectF(1, 1, WIDTH - 1, height - 1);
            int alpha = (opacity * 255 + 50) / 100 << 24;
            paint.setShader(new LinearGradient(0, 0, WIDTH, height,
                    alpha | 0x142639, alpha | 0x0c1426, Shader.TileMode.CLAMP));
            canvas.drawRoundRect(bounds, RADIUS, RADIUS, paint);
            paint.setShader(null);
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(2);
            paint.setColor(0x32d4ecff);
            canvas.drawRoundRect(bounds, RADIUS, RADIUS, paint);
            paint.setStyle(Paint.Style.FILL);
        }
        paint.setColor(Color.WHITE);
        if (showIcon) drawIcon(canvas, paint, height / 2f, fields[4]);
        canvas.translate(left, (height - textHeight) / 2f);
        title.draw(canvas);
        if (body != null) {
            canvas.translate(0, title.getHeight() + 5);
            body.draw(canvas);
        }
        ByteArrayOutputStream png = new ByteArrayOutputStream();
        boolean ok = card.compress(Bitmap.CompressFormat.PNG, 100, png);
        card.recycle();
        return ok ? png.toByteArray() : null;
    }
}
