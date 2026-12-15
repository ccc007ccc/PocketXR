package org.pocketxr;

import android.content.Context;
import android.net.Uri;
import android.os.Bundle;
import org.json.JSONObject;
import java.io.File;
import java.io.FileOutputStream;
import java.lang.reflect.Method;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;

final class PlatformSelfTest {
    static void run(Context context) {
        JSONObject result = new JSONObject();
        try {
            Class<?> keys = Class.forName("org.venture_emu.venture.Keys");
            Method seal = keys.getDeclaredMethod("seal", byte[].class, byte[].class);
            Method unseal = keys.getDeclaredMethod("unseal", byte[].class, byte[].class);
            seal.setAccessible(true); unseal.setAccessible(true);
            byte[] sample = "PocketXR vault test".getBytes(StandardCharsets.UTF_8);
            byte[] associatedData = "PocketXR test context".getBytes(StandardCharsets.UTF_8);
            byte[] sealed = (byte[])seal.invoke(null, sample, associatedData);
            boolean vault = sealed != null && Arrays.equals(sample, (byte[])unseal.invoke(null, sealed, associatedData))
                    && unseal.invoke(null, sealed, new byte[]{1}) == null;
            boolean rejected = new JSONObject(PlatformAccount.finishSignIn("oculus://invalid")).has("error");
            boolean audio = AudioBridge.selfTest();
            boolean signedIn = new JSONObject(PlatformAccount.status()).optBoolean("signed_in");
            boolean provider = false;
            if (!signedIn) {
                Bundle query = new Bundle();
                query.putString("request", "{\"app_id\":\"1856672347794301\",\"operation\":\"prepare\"}");
                Bundle reply = context.getContentResolver().call(Uri.parse("content://org.pocketxr.platform"), "sdk", null, query);
                provider = reply != null && new JSONObject(reply.getString("reply")).getInt("error") == -20001;
            }
            result.put("keystore_roundtrip", vault).put("callback_rejected", rejected).put("audio_pipe_roundtrip", audio)
                    .put("signed_out_provider_checked", provider).put("signed_in", signedIn)
                    .put("success", vault && rejected && audio && (provider || signedIn));
        } catch (Exception error) { try { result.put("success", false).put("error", error.getClass().getSimpleName()); } catch (Exception ignored) {} }
        try {
            File directory = new File(context.getFilesDir(), "diagnostics"); directory.mkdirs();
            try (FileOutputStream output = new FileOutputStream(new File(directory, "platform-self-test.json"))) {
                output.write(result.toString().getBytes(StandardCharsets.UTF_8));
            }
        } catch (Exception ignored) {}
    }
}
