// The app icon's long-press shortcuts (src/main/shortcuts.xml): "Choose a driver package" and "Use the phone's own driver",
// as the rows in Settings > System, for when those can't be reached: a package that draws garbage or closes the app, or
// a phone whose own driver stops it before the start screen. No window of its own: a question if the app is open (it has
// to restart, the driver is loaded once), the system's file picker, then the app. Not exported: the system starts a
// shortcut as the app itself, and no other app can change the driver. From LASRecompAndroid by mamcjr (MIT).
package com.lasrecomp;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.util.Log;
import android.widget.Toast;
import java.io.File;

public class DriverShortcutActivity extends Activity {
    private static final String TAG = "LASRecomp";
    private static final String CHOOSE = "com.lasrecomp.action.CHOOSE_DRIVER";  // (the other one: PHONE_DRIVER)
    private static final int PICK = 1;
    private boolean picking;  // (the file picker is up: its result comes here even if this activity was made again)

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        picking = state != null && state.getBoolean("picking");
        if (picking) return;
        boolean choose = CHOOSE.equals(getIntent().getAction());
        if (!choose && !LASRecompActivity.hasDriverPackage(this)) {  // (the phone's own already: just the app)
            startApp(false);
            return;
        }
        if (!LASRecompActivity.isOpen()) {
            go(choose);
            return;
        }
        new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert).setTitle("ReAwakening")
            .setMessage("ReAwakening is open and has to restart to change the driver. Progress since your last save will be lost.")
            .setPositiveButton("Continue", (d, w) -> go(choose))
            .setNegativeButton("Cancel", (d, w) -> finish())
            .setOnCancelListener(d -> finish())
            .show();
    }

    @Override
    protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        out.putBoolean("picking", picking);
    }

    private void go(boolean choose) {
        if (!choose) {
            Log.i(TAG, "shortcut: the phone's own driver");
            LASRecompActivity.dropDriverPackage(this);
            startApp(true);
            return;
        }
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        try {
            startActivityForResult(i, PICK);
            picking = true;
        } catch (Exception e) {
            Log.e(TAG, "file picker: " + e);
            Toast.makeText(this, "The file picker couldn't open.", Toast.LENGTH_LONG).show();
            finish();
        }
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        Uri f = result == RESULT_OK && data != null ? data.getData() : null;
        if (request != PICK || f == null) {
            finish();
            return;
        }
        new Thread(() -> {
            String name = LASRecompActivity.copyDriver(this, f);
            runOnUiThread(() -> {
                if (name.isEmpty()) {
                    Toast.makeText(this, "That file isn't a driver package (.zip or .so).", Toast.LENGTH_LONG).show();
                    finish();
                    return;
                }
                Log.i(TAG, "shortcut: driver package " + name);
                startApp(true);
            });
        }, "copy-driver").start();
    }

    // changed: a new process if the app ran in this one (LASRecompActivity.restartApp), with no question about the last
    // start's driver (runtime/nvn/vulkan/android_driver.c)
    private void startApp(boolean changed) {
        if (changed) new File(getFilesDir(), "driver_start_check").delete();
        boolean restart = changed && LASRecompActivity.hasRun();
        Intent i = getPackageManager().getLaunchIntentForPackage(getPackageName());
        if (i != null) {
            i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | (restart ? Intent.FLAG_ACTIVITY_CLEAR_TASK : 0));
            startActivity(i);
        }
        if (restart) System.exit(0);
        finish();
    }
}
