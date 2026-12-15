package org.pocketxr;

import android.app.Activity;
import android.os.Bundle;

/** Cold-start the runtime provider without opening the console or reading extras. */
public final class WakeActivity extends Activity {
    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        finish();
    }
}
