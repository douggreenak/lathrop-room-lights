package com.lathrop.roomlights;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

/** After an update replaces the app, open it again. */
public class ReplacedReceiver extends BroadcastReceiver {
    @Override public void onReceive(Context c, Intent i) {
        try { c.startActivity(new Intent(c, MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)); } catch (Exception ignored) {}
    }
}
