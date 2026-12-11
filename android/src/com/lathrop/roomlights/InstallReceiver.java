package com.lathrop.roomlights;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInstaller;
import android.util.Log;

/** Gets the result of the in-app update. If Android needs the user to confirm, shows its install screen. */
public class InstallReceiver extends BroadcastReceiver {
    @Override public void onReceive(Context c, Intent i) {
        int st = i.getIntExtra(PackageInstaller.EXTRA_STATUS, -1);
        Log.i("RoomLights", "install status " + st + " " + i.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE));
        if (st == PackageInstaller.STATUS_PENDING_USER_ACTION) {
            Intent a = (Intent) i.getParcelableExtra(Intent.EXTRA_INTENT);
            if (a != null) c.startActivity(a.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        }
    }
}
