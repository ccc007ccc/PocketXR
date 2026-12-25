// SPDX-License-Identifier: GPL-3.0-or-later
package org.meumeu.wivrn;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.util.Base64;
import java.io.ByteArrayOutputStream;
import java.nio.charset.StandardCharsets;

/** Draw synthetic cards on Android. Writes one PNG to stdout. */
public final class NotificationCardProbe {
    public static void main(String[] args) throws Exception {
        // app_process starts outside Zygote. Newer Android versions defer
        // font initialization to application startup, which it skips.
        if (android.graphics.Typeface.DEFAULT == null) {
            android.graphics.Typeface.class.getMethod("loadPreinstalledSystemFontMap").invoke(null);
        }
        Bitmap icon = Bitmap.createBitmap(64, 64, Bitmap.Config.ARGB_8888);
        Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        paint.setColor(0xffeb5626);
        Canvas canvas = new Canvas(icon);
        canvas.drawCircle(32, 32, 32, paint);
        paint.setColor(0xff3956e0);
        canvas.drawCircle(32, 32, 15, paint);
        ByteArrayOutputStream png = new ByteArrayOutputStream();
        icon.compress(Bitmap.CompressFormat.PNG, 100, png);
        String data = Base64.encodeToString(png.toByteArray(), Base64.NO_WRAP | Base64.URL_SAFE | Base64.NO_PADDING);
        String[] samples = {
            "PXN3\torg.test\t周末骑行小组 🚲\t明天九点在东门集合。记得带上头盔和水，我们沿河骑到公园，再去咖啡店休息一下。\t" + data +
                "\t80\t19\t1\t3\t1\t8,32,2000,12,50,20,0,0,22,38,64,14,24,29,10,45,83,0,-45,25,30,15,0,-9,1,0,0,0,0,0,0,22",
            "PXN2\torg.test\tMusic · 100%\t\t\t60\t10\t0\t1\t0",
            "PXN2\torg.test\t会议提醒 · Team sync 🗓️\t设计评审将在 5 分钟后开始\tbad-base64!\t120\t100\t3\t10\t1",
            "PXN1\torg.test\t" + "💬长标题".repeat(32) + "\t" + "unbroken".repeat(32) + "\t"};
        if (NotificationCard.render("PXN1\tbad".getBytes(StandardCharsets.UTF_8)) != null) throw new AssertionError();
        if (NotificationCard.render((samples[1] + "\t").getBytes(StandardCharsets.UTF_8)) != null) throw new AssertionError();
        if (NotificationCard.render(samples[1].replace("10", "no").getBytes(StandardCharsets.UTF_8)) != null) throw new AssertionError();
        Bitmap sheet = Bitmap.createBitmap(680, 680, Bitmap.Config.ARGB_8888);
        Canvas target = new Canvas(sheet);
        target.drawColor(0xff697785);
        int y = 16;
        int index = 0;
        for (String message : samples) {
            byte[] bytes = NotificationCard.render(message.getBytes(StandardCharsets.UTF_8));
            Bitmap card = BitmapFactory.decodeByteArray(bytes, 0, bytes.length);
            if (card.getWidth() != 640 || card.getHeight() > 185 || card.getHeight() < 74) throw new AssertionError();
            int mid = card.getHeight() / 2;
            int expected = new int[]{0, 26, 255, 0}[index];
            if (Math.abs((card.getPixel(620, mid) >>> 24) - expected) > 1 || card.getPixel(0, 0) != 0)
                throw new AssertionError("Opacity or corner mask");
            if (index == 0 && (card.getPixel(64, mid) != 0xff3956e0 || card.getPixel(42, mid) != 0xffeb5626))
                throw new AssertionError("Icon colors changed");
            if (index == 0 || index == 3) {
                for (int row = 0; row < card.getHeight(); ++row)
                    for (int x = 0; x < 30; ++x)
                        if (card.getPixel(x, row) != 0 || card.getPixel(639 - x, row) != 0)
                            throw new AssertionError("Card content inside the bevel");
            }
            if (index == 1 && card.getHeight() >= 100) throw new AssertionError("Empty icon slot");
            if (index == 2 && card.getPixel(64, mid + 5) != 0xff8ff4e5) throw new AssertionError("Fallback icon");
            target.drawBitmap(card, 20, y, null);
            y += card.getHeight() + 16;
            ++index;
        }
        Bitmap result = Bitmap.createBitmap(sheet, 0, 0, 680, y);
        if (!result.compress(Bitmap.CompressFormat.PNG, 100, System.out)) throw new AssertionError();
        System.out.flush();
    }
}
