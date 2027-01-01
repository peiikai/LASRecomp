// LAS Recomp on Android: SDL's activity runs the runtime (libmain.so, runtime/main.c). Before the native code starts,
// the shipped resources (assets/res: the start screen's font, the fallback fonts, the icon) are copied to
// <internal files>/res, where runtime/platform/linux.c (plat_exe_path) and runtime/paths.c find them, as next to the
// desktop executable. The data folder (game files, saves, settings, the log) is <external files>:
// Android/data/com.lasrecomp.android/files.
// The game files folder is picked with Android's own folder picker (SDL has none for folders), which gives a
// content:// folder rather than a path: the setup copies the game files from it through the storage framework
// (importGameFiles), into the data folder, where the runtime reads them as files. From LASRecompAndroid by mamcjr (MIT).
package com.lasrecomp;

import android.content.ContentResolver;
import android.content.Intent;
import android.content.res.AssetManager;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.provider.DocumentsContract;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;

import org.libsdl.app.SDLActivity;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

public class LASRecompActivity extends SDLActivity {
    private static final String TAG = "LASRecomp";

    @Override
    protected String[] getLibraries() {
        return new String[] {"SDL3", "shaderc_shared", "avutil", "avcodec", "avformat", "swscale", "main"};
    }

    @Override
    protected void onCreate(Bundle state) {
        try {
            copyAssets("res", new File(getFilesDir(), "res"));
            Os.setenv("LARECOMP_NATIVE_LIB_DIR", getApplicationInfo().nativeLibraryDir, true);
            Os.setenv("LARECOMP_GEN_DIR", new File(getFilesDir(), "gen").getAbsolutePath(), true);
            // the app's folder on a removable SD card, if one is in (runtime/ui/launcher.mm storage_rows: the data
            // folder there or in internal storage, both usable by path without any permission)
            String sd = "";
            for (File f : getExternalFilesDirs(null))
                if (f != null && Environment.isExternalStorageRemovable(f) &&
                    Environment.MEDIA_MOUNTED.equals(Environment.getExternalStorageState(f))) { sd = f.getAbsolutePath(); break; }
            Os.setenv("LARECOMP_ANDROID_SD_DIR", sd, true);
            File driver = customDriver();  // (runtime/nvn/vulkan/android_driver.c: none = the system's)
            Os.setenv("LARECOMP_VK_DRIVER", driver != null ? driver.getAbsolutePath() : "", true);
            String[] pkg = driverPackage(driver);  // (shown by the Vulkan driver row and the FPS overlay)
            Os.setenv("LARECOMP_VK_DRIVER_NAME", pkg[0], true);
            Os.setenv("LARECOMP_VK_DRIVER_AUTHOR", pkg[1], true);
            // (the system's driver: no package start to check - a start check left from one, e.g. after "Use the
            // phone's own driver", would ask wrongly once the same package is back)
            if (driver == null) new File(getFilesDir(), "driver_start_check").delete();
            // (a screen of 600 dp or more: runtime/platform/android_storage.c, read while libmain loads)
            Os.setenv("LARECOMP_ANDROID_TABLET", getResources().getConfiguration().smallestScreenWidthDp >= 600 ? "1" : "0", true);
            // (restartApp's note, once: PLAY goes on after the restart - runtime/main.c)
            if (new File(getFilesDir(), "restart_play").delete()) Os.setenv("LARECOMP_RESTART_PLAY", "1", true);
            // the desktop's debug and test switches (docs/debug-hooks.md) from the launch, in debuggable builds only (the
            // activity is exported: in a release build any app could start it with switches set):
            //   adb shell am start -n com.lasrecomp.android/com.lasrecomp.LASRecompActivity --es LARECOMP_LOG_SKIPS 1
            boolean debuggable = (getApplicationInfo().flags & android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE) != 0;
            Bundle extras = debuggable && getIntent() != null ? getIntent().getExtras() : null;
            if (extras != null)
                for (String k : extras.keySet())
                    if (k.startsWith("LARECOMP_") && extras.get(k) != null) {
                        Os.setenv(k, String.valueOf(extras.get(k)), true);
                        Log.i(TAG, "launch switch " + k + "=" + extras.get(k));
                    }
        } catch (IOException | ErrnoException e) {
            Log.e(TAG, "setting up the app's files: " + e);
        }
        unpackBuilder();
        self = this;
        super.onCreate(state);
        setWindowStyle(true);  // (SDL's immersive full screen: no status or navigation bar)
    }

    // A whole small file as text. InputStream.readAllBytes() is API 33 and minSdk is 30: before Android 13 it throws
    // NoSuchMethodError, which the IOException catches don't see, and the app closes at start (#1016)
    private static String readText(File f) throws IOException {
        return new String(java.nio.file.Files.readAllBytes(f.toPath()));
    }

    // The game code builder's files (assets/gen.zip: zig's lib/, the headers) into <internal files>/gen, once per
    // install or update, on a thread of its own: thousands of files. gen/.ready marks it done (runtime/gamebuild.c waits
    // for it).
    private void unpackBuilder() {
        File dir = new File(getFilesDir(), "gen"), ready = new File(dir, ".ready");
        String stamp;
        try {
            stamp = Long.toString(getPackageManager().getPackageInfo(getPackageName(), 0).lastUpdateTime);
        } catch (Exception e) {
            stamp = "?";
        }
        try {
            if (readText(ready).equals(stamp)) return;
        } catch (IOException e) {
            // (not unpacked yet, or from another install)
        }
        final String id = stamp;
        new Thread(() -> {
            long t0 = System.nanoTime();
            ready.delete();
            deleteTree(dir);
            byte[] buf = new byte[1 << 16];
            try (ZipInputStream z = new ZipInputStream(new java.io.BufferedInputStream(getAssets().open("gen.zip"), 1 << 16))) {
                for (ZipEntry e; (e = z.getNextEntry()) != null; ) {
                    File f = new File(dir, e.getName());
                    if (!f.getCanonicalPath().startsWith(dir.getCanonicalPath() + File.separator)) continue;
                    if (e.isDirectory()) { f.mkdirs(); continue; }
                    f.getParentFile().mkdirs();
                    try (OutputStream o = new FileOutputStream(f)) {
                        for (int k; (k = z.read(buf)) > 0; ) o.write(buf, 0, k);
                    }
                }
                try (OutputStream o = new FileOutputStream(ready)) { o.write(id.getBytes()); }
                Log.i(TAG, "game code builder unpacked in " + (System.nanoTime() - t0) / 1000000 + " ms");
            } catch (IOException e) {
                Log.e(TAG, "unpacking the game code builder: " + e);
            }
        }, "unpack-builder").start();
    }

    // ---- the Vulkan driver package (Settings > Game files: runtime/ui/launcher.mm). It takes effect at the next start:
    // the driver is loaded before the start screen. From LASRecompAndroid by mamcjr (MIT).
    public void pickDriver() {
        runOnUiThread(() -> {
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("*/*");
            try {
                startActivityForResult(i, PICK_DRIVER);
            } catch (Exception e) {
                Log.e(TAG, "file picker: " + e);
                nativeDriverPicked("");
            }
        });
    }

    // The package into <external files>/drivers, in place of any there; its name, or "" (not a .zip / .so, or the copy
    // failed). This and the next four are DriverShortcutActivity's too.
    static String copyDriver(android.content.Context ctx, Uri f) {
        String name = "driver.zip";
        try (Cursor c = ctx.getContentResolver().query(f, new String[] {android.provider.OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst() && !c.isNull(0)) name = c.getString(0);
        } catch (Exception ignored) {
        }
        String low = name.toLowerCase();
        if ((!low.endsWith(".zip") && !low.endsWith(".so")) || name.contains("/")) return "";
        File dir = new File(ctx.getExternalFilesDir(null), "drivers");
        deleteTree(dir);
        dir.mkdirs();
        try (InputStream in = ctx.getContentResolver().openInputStream(f); OutputStream o = new FileOutputStream(new File(dir, name))) {
            if (in == null) return "";
            byte[] buf = new byte[1 << 16];
            for (int k; (k = in.read(buf)) > 0; ) o.write(buf, 0, k);
            return name;
        } catch (Exception e) {
            Log.e(TAG, "driver package: " + e);
            return "";
        }
    }

    static void dropDriverPackage(android.content.Context ctx) {
        deleteTree(new File(ctx.getExternalFilesDir(null), "drivers"));
        deleteTree(new File(ctx.getFilesDir(), "drivers"));
    }

    static boolean hasDriverPackage(android.content.Context ctx) {
        File[] custom = new File(ctx.getExternalFilesDir(null), "drivers").listFiles((dir, n) -> n.endsWith(".so") || n.endsWith(".zip"));
        return custom != null && custom.length > 0;
    }

    static boolean hasRun() { return self != null; }  // (in this process: a driver is loaded)
    static boolean isOpen() { return self != null && !self.isDestroyed(); }

    public void useSystemDriver() {
        dropDriverPackage(this);
        nativeDriverPicked("-");
    }

    // ---- the device's own vibration motor (runtime/hle/input.c, "Rumble on this device"): amplitude 1-255 for ms, renewed
    // from there while the game goes on, 0 stops it. As a game's vibration, not touch feedback: with the phone's touch
    // vibration off, Xiaomi's system ignored that. From LASRecompAndroid by mamcjr (MIT).
    private android.os.Vibrator vibrator;

    private android.os.Vibrator vibrator() {
        if (vibrator == null) vibrator = (android.os.Vibrator) getSystemService(VIBRATOR_SERVICE);
        return vibrator;
    }

    public boolean hasVibrator() { return vibrator() != null && vibrator().hasVibrator(); }

    public void vibrate(int amplitude, int ms) {
        android.os.Vibrator v = vibrator();
        if (v == null) return;
        if (amplitude <= 0) { v.cancel(); return; }
        int a = v.hasAmplitudeControl() ? Math.min(amplitude, 255) : android.os.VibrationEffect.DEFAULT_AMPLITUDE;
        v.vibrate(android.os.VibrationEffect.createOneShot(ms, a), new android.media.AudioAttributes.Builder()
            .setUsage(android.media.AudioAttributes.USAGE_GAME).build());
    }

    // ---- a Vulkan driver error that stops the app (runtime/platform/linux.c plat_fatal_notice). The driver is loaded
    // before the start screen, so its Settings rows can't be reached when it fails: this dialog chooses another
    // package, or goes back to the phone's own driver, and starts the app again; else it closes. Blocks the calling
    // (native) thread until then. From LASRecompAndroid by mamcjr after LASRecomp-Android-Plus (both MIT).
    private static final Object dlgLock = new Object();
    private static boolean dlgDone;
    private static String dlgText;
    private static LASRecompActivity self;
    private static boolean dlgRetry;  // (the start check, android_driver.c: Close is "Try again", and goes on)

    public static void driverDialogRetry(boolean on) { dlgRetry = on; }

    public static boolean driverErrorDialog(String text) {
        LASRecompActivity a = self;
        if (a == null) return false;
        synchronized (dlgLock) { dlgDone = false; dlgText = text; }
        a.runOnUiThread(() -> a.showDriverError(null));
        synchronized (dlgLock) {
            while (!dlgDone) {
                try { dlgLock.wait(); } catch (InterruptedException e) { break; }
            }
        }
        return true;
    }

    // ---- the start screen's update check (runtime/ui/launcher.mm update_thread; desktops run curl): GitHub's releases
    // list into a file. Called on the check's own thread. False: offline, an error status, or anything unexpected.
    public static boolean fetchUrl(String url, String path, String userAgent) {
        java.net.HttpURLConnection c = null;
        try {
            c = (java.net.HttpURLConnection) new java.net.URL(url).openConnection();
            c.setConnectTimeout(15000);
            c.setReadTimeout(15000);
            c.setRequestProperty("Accept", "application/vnd.github+json");
            c.setRequestProperty("User-Agent", userAgent);
            if (c.getResponseCode() != 200) return false;
            try (InputStream in = c.getInputStream(); OutputStream out = new FileOutputStream(path)) {
                byte[] buf = new byte[65536];
                long total = 0;
                for (int n; (n = in.read(buf)) > 0 && total < (8L << 20); total += n) out.write(buf, 0, n);
            }
            return true;
        } catch (Exception e) {
            Log.w("LASRecomp", "update check: " + e);
            new File(path).delete();
            return false;
        } finally {
            if (c != null) c.disconnect();
        }
    }

    private void showDriverError(String extra) {
        String msg = dlgText + (extra != null ? "\n\n" + extra : "");
        android.app.AlertDialog.Builder b = new android.app.AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle("ReAwakening").setMessage(msg).setCancelable(false);
        b.setPositiveButton("Choose a driver package", (d, w) -> {
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("*/*");
            try {
                startActivityForResult(i, PICK_DRIVER_RECOVER);
            } catch (Exception e) {
                Log.e(TAG, "file picker: " + e);
                showDriverError("The file picker couldn't open.");
            }
        });
        b.setNegativeButton(dlgRetry ? "Try again" : "Close", (d, w) -> {
            synchronized (dlgLock) { dlgDone = true; dlgLock.notifyAll(); }
        });
        if (hasDriverPackage(this))
            b.setNeutralButton("Use the phone's own driver", (d, w) -> {
                dropDriverPackage(this);
                restartApp();
            });
        b.show();
    }

    // The touch layer's text prompt (plat_touch_prompt): a dialog with a text field over the game, from any thread.
    private android.app.AlertDialog prompt;

    public void showPrompt(int serial, String title, String hint, byte[] initial, int maxLen, String ok, String cancel) {
        runOnUiThread(() -> {
            closePromptNow();
            android.app.AlertDialog.Builder db = new android.app.AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert);
            android.widget.EditText f = new android.widget.EditText(db.getContext());  // (the dialog's dark look)
            f.setSingleLine(true);
            f.setTextColor(0xFFFFFFFF);
            f.setHintTextColor(0x99FFFFFF);
            f.setHint(hint);
            f.setInputType(android.text.InputType.TYPE_CLASS_TEXT | android.text.InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
            f.setImeOptions(android.view.inputmethod.EditorInfo.IME_ACTION_DONE);  // (landscape: the keyboard's own full-screen field, no room for the dialog's)
            if (maxLen > 0) f.setFilters(new android.text.InputFilter[] {new android.text.InputFilter.LengthFilter(maxLen)});
            f.setText(new String(initial, java.nio.charset.StandardCharsets.UTF_8));
            f.selectAll();
            int pad = (int)(20 * getResources().getDisplayMetrics().density);
            android.widget.FrameLayout box = new android.widget.FrameLayout(db.getContext());
            box.setPadding(pad, pad / 2, pad, 0);
            box.addView(f);
            android.app.AlertDialog d = db
                .setTitle(title).setView(box)
                .setPositiveButton(ok, (x, w) -> { prompt = null; nativePromptDone(serial, f.getText().toString().getBytes(java.nio.charset.StandardCharsets.UTF_8)); })
                .setNegativeButton(cancel, (x, w) -> { prompt = null; nativePromptDone(serial, null); })
                .setOnCancelListener(x -> { prompt = null; nativePromptDone(serial, null); })
                .create();
            f.setOnEditorActionListener((v, action, e) -> {
                if (action != android.view.inputmethod.EditorInfo.IME_ACTION_DONE) return false;
                d.getButton(android.app.AlertDialog.BUTTON_POSITIVE).performClick();
                return true;
            });
            d.getWindow().setSoftInputMode(android.view.WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE);
            prompt = d;
            d.show();
        });
    }

    public void closePrompt() { runOnUiThread(this::closePromptNow); }

    private void closePromptNow() {
        if (prompt != null) prompt.dismiss();
        prompt = null;
    }

    // Starts the app again (a new process: the driver is chosen at start). Started while the app is in front (an alarm
    // would be a background start, which Android 14+ blocks), then this process ends and the system starts a new one
    // for it.
    public void restartApp() {
        // (a restart the app asked for is no silent end: the driver start check, runtime/nvn/vulkan/android_driver.c -
        // the same package picked again in its dialog would otherwise ask again at the next start)
        new File(getFilesDir(), "driver_start_check").delete();
        // (PLAY asked for it: the new process, which doesn't get this one's environment, goes on into the game)
        if (Os.getenv("LARECOMP_RESTART_PLAY") != null)
            try {
                new File(getFilesDir(), "restart_play").createNewFile();
            } catch (IOException e) {
                Log.e(TAG, "restart to play: " + e);  // (it stays on the start screen)
            }
        runOnUiThread(() -> {
            Intent i = getPackageManager().getLaunchIntentForPackage(getPackageName());
            if (i != null) {
                i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
                startActivity(i);
            }
            System.exit(0);
        });
    }

    // The Vulkan driver: the first driver package in <external files>/drivers - an adrenotools .zip (Turnip builds as
    // other emulators use them) or a bare .so - unpacked into internal storage (a driver can't be loaded from shared
    // storage), again only when it changed. None there: the system's driver. From LASRecompAndroid by mamcjr (MIT).
    private File customDriver() throws IOException {
        File src = new File(getExternalFilesDir(null), "drivers");
        src.mkdirs();
        File[] files = src.listFiles((d, n) -> n.endsWith(".so") || n.endsWith(".zip"));
        if (files == null || files.length == 0) return null;
        java.util.Arrays.sort(files);
        File f = files[0];
        File dir = new File(getFilesDir(), "drivers/" + f.getName().replaceAll("\\.(so|zip)$", ""));
        File stamp = new File(dir, ".source");
        String id = f.length() + ":" + f.lastModified();
        File lib = findLib(dir);
        try {
            if (lib != null && id.equals(readText(stamp))) return lib;
        } catch (IOException e) {
            // (not unpacked yet)
        }
        deleteTree(dir);
        dir.mkdirs();
        byte[] buf = new byte[1 << 16];
        if (f.getName().endsWith(".so")) {
            try (InputStream in = new java.io.FileInputStream(f); OutputStream o = new FileOutputStream(new File(dir, f.getName()))) {
                for (int k; (k = in.read(buf)) > 0; ) o.write(buf, 0, k);
            }
        } else {
            try (ZipInputStream z = new ZipInputStream(new java.io.FileInputStream(f))) {
                for (ZipEntry e; (e = z.getNextEntry()) != null; ) {
                    String n = new File(e.getName()).getName();
                    if (e.isDirectory() || !(n.endsWith(".so") || n.equals("meta.json"))) continue;
                    try (OutputStream o = new FileOutputStream(new File(dir, n))) {
                        for (int k; (k = z.read(buf)) > 0; ) o.write(buf, 0, k);
                    }
                }
            }
        }
        lib = findLib(dir);
        if (lib != null) try (OutputStream o = new FileOutputStream(stamp)) { o.write(id.getBytes()); }
        Log.i(TAG, "Vulkan driver: " + f.getName() + " -> " + lib);
        return lib;
    }

    // What the package calls itself and who made it, to tell several Turnip builds apart (their GPU name is the same):
    // meta.json's name ("Turnip v26.3.0-R6") and author; without a name the .zip's own, less its extension
    // (customDriver's folder). A bare .so has none: "" (vk_driver_package then shows what the driver says). Both "" for
    // the phone's own driver.
    private static String[] driverPackage(File lib) {
        if (lib == null) return new String[] {"", ""};
        String name = "", author = "";
        File meta = new File(lib.getParentFile(), "meta.json");
        if (meta.isFile()) {
            try {  // (Files: InputStream.readAllBytes needs Android 13)
                org.json.JSONObject j = new org.json.JSONObject(new String(java.nio.file.Files.readAllBytes(meta.toPath())));
                name = shortText(j.optString("name", ""));
                author = shortText(j.optString("author", ""));
            } catch (Exception e) {
                Log.w(TAG, "driver package meta.json: " + e);
            }
        }
        String file = lib.getParentFile().getName();
        if (name.isEmpty() && !lib.getName().equals(file + ".so")) name = shortText(file);
        return new String[] {name, author};
    }

    // One line of at most 48 characters, without what the menus' fonts can't draw (emoji)
    private static String shortText(String s) {
        s = s.replaceAll("[\\p{Cntrl}\\x{10000}-\\x{10FFFF}]", " ").trim().replaceAll(" +", " ");
        return s.length() <= 48 ? s : s.substring(0, 45) + "...";
    }

    // The driver in a package: meta.json's libraryName (adrenotools packages), else the library named like a Vulkan
    // driver (vulkan.*.so, libvulkan_*.so), else the first: a package can carry helper libraries beside it
    private static File findLib(File dir) {
        File meta = new File(dir, "meta.json");
        if (meta.isFile()) {
            try {
                String name = new org.json.JSONObject(readText(meta)).optString("libraryName", "");
                File lib = new File(dir, new File(name).getName());
                if (!name.isEmpty() && lib.isFile()) return lib;
            } catch (Exception e) {
                Log.w(TAG, "driver package meta.json: " + e);
            }
        }
        File[] libs = dir.listFiles((d, n) -> n.endsWith(".so"));
        if (libs == null || libs.length == 0) return null;
        java.util.Arrays.sort(libs);
        for (File l : libs)
            if (l.getName().startsWith("vulkan.") || l.getName().startsWith("libvulkan")) return l;
        return libs[0];
    }

    private static void deleteTree(File f) {
        File[] kids = f.listFiles();
        if (kids != null) for (File k : kids) deleteTree(k);
        f.delete();
    }

    private void copyAssets(String from, File to) throws IOException {
        AssetManager am = getAssets();
        String[] names = am.list(from);
        if (names == null) return;
        to.mkdirs();
        for (String n : names) {
            try (InputStream in = am.open(from + "/" + n); OutputStream o = new FileOutputStream(new File(to, n))) {
                byte[] buf = new byte[1 << 16];
                for (int k; (k = in.read(buf)) > 0; ) o.write(buf, 0, k);
            }
        }
    }

    // ---- the game files folder (runtime/platform/android_storage.c)
    private static final int PICK_GAME_FOLDER = 0x4c41;  // (SDL's own dialogs use other request codes)
    private static final int PICK_DRIVER = 0x4c42;
    private static final int PICK_DRIVER_RECOVER = 0x4c43;  // (from the driver error dialog: the package, then a restart)
    static native void nativeDriverPicked(String result);  // a package's name, "-" the system's again, "" not a driver

    static native void nativeFolderPicked(String uri);  // null: cancelled
    static native void nativeFilesPicked(String[] paths);  // empty: cancelled, null: no file picker
    static native void nativePromptDone(int serial, byte[] text);  // null: cancelled
    static native void nativeImportProgress(long done, long total);
    static native boolean nativeImportCancelled();

    // ---- files for the start screen (Settings > Game font's Import fonts: runtime/ui/launcher.mm). The system's picker
    // gives content:// links, not paths, so each picked .ttf / .bfttf is copied under the cache folder by its own name
    // first; other files are passed by name only (the import skips them).
    private static final int PICK_FILES = 0x4c44;

    public void pickFiles() {
        runOnUiThread(() -> {
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("*/*");
            i.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
            try {
                startActivityForResult(i, PICK_FILES);
            } catch (Exception e) {
                Log.e(TAG, "file picker: " + e);
                nativeFilesPicked(null);
            }
        });
    }

    private String[] copyPicked(List<Uri> picks) {
        File dir = new File(getCacheDir(), "picked");
        deleteTree(dir);
        dir.mkdirs();
        List<String> out = new ArrayList<>();
        for (Uri f : picks) {
            String name = null;
            try (Cursor c = getContentResolver().query(f, new String[] {android.provider.OpenableColumns.DISPLAY_NAME}, null, null, null)) {
                if (c != null && c.moveToFirst() && !c.isNull(0)) name = c.getString(0);
            } catch (Exception ignored) {
            }
            if (name == null || name.isEmpty() || name.contains("/")) continue;
            File dst = new File(dir, name);
            out.add(dst.getPath());
            String low = name.toLowerCase();
            if (!low.endsWith(".ttf") && !low.endsWith(".bfttf")) continue;
            try (InputStream in = getContentResolver().openInputStream(f); OutputStream o = new FileOutputStream(dst)) {
                if (in == null) continue;
                byte[] buf = new byte[1 << 16];
                for (int k; (k = in.read(buf)) > 0; ) o.write(buf, 0, k);
            } catch (Exception e) {  // (the import reports it as not copied)
                Log.e(TAG, "picked file: " + e);
                dst.delete();
            }
        }
        return out.toArray(new String[0]);
    }

    // ---- saves (Settings > Storage: runtime/saves.c, runtime/ui/launcher.mm). The system's pickers give content://
    // links: a picked saves file is copied to the cache folder first, and an export written to the link chosen.
    static native void nativeSavesPicked(String[] paths);  // empty: cancelled, null: no picker or no copy
    static native void nativeSavesExported(int result);  // 1 written, 0 cancelled, -1 failed
    private static final int PICK_SAVES = 0x4c53, EXPORT_SAVES = 0x4c45;
    private String exportFrom;

    public void pickSaves() {
        runOnUiThread(() -> {
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("*/*");  // (a .zip a cloud app or a PC put there may carry any type; savedataN.bin has none)
            i.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
            try {
                startActivityForResult(i, PICK_SAVES);
            } catch (Exception e) {
                Log.e(TAG, "file picker: " + e);
                nativeSavesPicked(null);
            }
        });
    }

    // Each picked file into its own folder (picked-saves/<n>/<its name>: two savedata0.bin from different places), with
    // its own modified time where the provider gives one (the import window shows it to tell two of one name apart); the
    // name shown in the import window is the file's own. null when one can't be copied.
    private String[] copySaves(List<Uri> picks) {
        File dir = new File(getCacheDir(), "picked-saves");
        deleteTree(dir);
        List<String> out = new ArrayList<>();
        for (int n = 0; n < picks.size(); n++) {
            Uri f = picks.get(n);
            String name = null;
            long modified = 0;
            try (Cursor c = getContentResolver().query(f, new String[] {android.provider.OpenableColumns.DISPLAY_NAME}, null, null, null)) {
                int k = c != null ? c.getColumnIndex(android.provider.OpenableColumns.DISPLAY_NAME) : -1;
                if (k >= 0 && c.moveToFirst() && !c.isNull(k)) name = c.getString(k);
            } catch (Exception ignored) {
            }
            try (Cursor c = getContentResolver().query(f, new String[] {android.provider.DocumentsContract.Document.COLUMN_LAST_MODIFIED}, null, null, null)) {
                int k = c != null ? c.getColumnIndex(android.provider.DocumentsContract.Document.COLUMN_LAST_MODIFIED) : -1;
                if (k >= 0 && c.moveToFirst() && !c.isNull(k)) modified = c.getLong(k);
            } catch (Exception ignored) {  // (not every provider has it)
            }
            if (name == null || name.isEmpty() || name.contains("/") || name.equals(".") || name.equals("..")) name = "picked";
            File sub = new File(dir, Integer.toString(n)), dst = new File(sub, name);
            sub.mkdirs();
            try (InputStream in = getContentResolver().openInputStream(f); OutputStream o = new FileOutputStream(dst)) {
                if (!copyStream(in, o)) throw new IOException("no stream");
                out.add(dst.getPath());
            } catch (Exception e) {
                Log.e(TAG, "picked saves: " + e);
                deleteTree(dir);
                return null;
            }
            if (modified > 0) dst.setLastModified(modified);
        }
        return out.toArray(new String[0]);
    }

    // ---- mods (the start screen's Mods page, Add mod...: runtime/ui/mods_ui.mm). The picked .zip is copied to the
    // cache by its own name (the mod's folder is named after it), then unpacked from there and removed.
    static native void nativeModZipCopying();
    static native void nativeModZipPicked(String path);  // "" cancelled, null no picker or no copy
    private static final int PICK_MOD_ZIP = 0x4c4d;

    public void pickModZip() {
        runOnUiThread(() -> {
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("*/*");  // (a .zip a cloud app or a PC put there may carry any type)
            try {
                startActivityForResult(i, PICK_MOD_ZIP);
            } catch (Exception e) {
                Log.e(TAG, "file picker: " + e);
                nativeModZipPicked(null);
            }
        });
    }

    private String copyModZip(Uri f) {
        File dir = new File(getCacheDir(), "picked-mod");
        deleteTree(dir);
        dir.mkdirs();
        String name = null;
        try (Cursor c = getContentResolver().query(f, new String[] {android.provider.OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            int k = c != null ? c.getColumnIndex(android.provider.OpenableColumns.DISPLAY_NAME) : -1;
            if (k >= 0 && c.moveToFirst() && !c.isNull(k)) name = c.getString(k);
        } catch (Exception ignored) {
        }
        if (name == null || name.isEmpty() || name.contains("/") || name.equals(".") || name.equals("..")) name = "mod.zip";
        File dst = new File(dir, name);
        try (InputStream in = getContentResolver().openInputStream(f); OutputStream o = new FileOutputStream(dst)) {
            if (!copyStream(in, o)) throw new IOException("no stream");
            return dst.getPath();
        } catch (Exception e) {
            Log.e(TAG, "picked mod: " + e);
            deleteTree(dir);
            return null;
        }
    }

    public void exportSaves(String from, String name) {
        runOnUiThread(() -> {
            exportFrom = from;
            Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("application/zip");
            i.putExtra(Intent.EXTRA_TITLE, name);
            try {
                startActivityForResult(i, EXPORT_SAVES);
            } catch (Exception e) {
                Log.e(TAG, "save picker: " + e);
                nativeSavesExported(-1);
            }
        });
    }

    private static boolean copyStream(InputStream in, OutputStream o) throws IOException {
        if (in == null || o == null) return false;
        byte[] buf = new byte[1 << 16];
        for (int k; (k = in.read(buf)) > 0; ) o.write(buf, 0, k);
        o.flush();
        return true;
    }

    // Called from the start screen's Choose... (any thread)
    public void pickGameFolder() {
        runOnUiThread(() -> {
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
            i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
            try {
                startActivityForResult(i, PICK_GAME_FOLDER);
            } catch (Exception e) {
                Log.e(TAG, "folder picker: " + e);
                nativeFolderPicked(null);
            }
        });
    }

    @Override
    protected void onResume() {
        super.onResume();
        PlayService.start(this);  // (keeps the game alive at the home screen: PlayService.java)
    }

    // ---- the battery for Show advanced information (runtime/platform/android_device.c): from the first time it shows,
    // the system's own broadcast, sent at once and then on each change
    static native void nativeBattery(int percent, int decidegrees);
    private android.content.BroadcastReceiver battery;

    public void watchBattery() {
        runOnUiThread(() -> {
            if (battery != null) return;
            battery = new android.content.BroadcastReceiver() {
                @Override
                public void onReceive(android.content.Context c, Intent i) {
                    int level = i.getIntExtra(android.os.BatteryManager.EXTRA_LEVEL, -1);
                    int scale = i.getIntExtra(android.os.BatteryManager.EXTRA_SCALE, 0);
                    nativeBattery(level >= 0 && scale > 0 ? level * 100 / scale : -1,
                                  i.getIntExtra(android.os.BatteryManager.EXTRA_TEMPERATURE, 0));
                }
            };
            registerReceiver(battery, new android.content.IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        });
    }

    @Override
    protected void onDestroy() {
        if (battery != null) unregisterReceiver(battery);
        PlayService.stop(this);
        super.onDestroy();
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        if (requestCode == PICK_DRIVER_RECOVER) {
            Uri f = resultCode == RESULT_OK && data != null ? data.getData() : null;
            String name = f != null ? copyDriver(this, f) : "";
            if (!name.isEmpty()) restartApp();
            else showDriverError(f != null ? "That file isn't a driver package (.zip or .so)." : null);
            return;
        }
        if (requestCode == PICK_DRIVER) {
            Uri f = resultCode == RESULT_OK && data != null ? data.getData() : null;
            if (f != null) new Thread(() -> nativeDriverPicked(copyDriver(this, f)), "copy-driver").start();
            return;
        }
        if (requestCode == PICK_FILES) {
            List<Uri> picks = new ArrayList<>();
            if (resultCode == RESULT_OK && data != null) {
                if (data.getClipData() != null)
                    for (int k = 0; k < data.getClipData().getItemCount(); k++) picks.add(data.getClipData().getItemAt(k).getUri());
                else if (data.getData() != null) picks.add(data.getData());
            }
            new Thread(() -> nativeFilesPicked(copyPicked(picks)), "copy-picked").start();
            return;
        }
        if (requestCode == PICK_SAVES) {
            List<Uri> picks = new ArrayList<>();
            if (resultCode == RESULT_OK && data != null) {
                if (data.getClipData() != null)
                    for (int k = 0; k < data.getClipData().getItemCount(); k++) picks.add(data.getClipData().getItemAt(k).getUri());
                else if (data.getData() != null) picks.add(data.getData());
            }
            if (picks.isEmpty()) { nativeSavesPicked(new String[0]); return; }
            new Thread(() -> nativeSavesPicked(copySaves(picks)), "copy-saves").start();
            return;
        }
        if (requestCode == PICK_MOD_ZIP) {
            Uri f = resultCode == RESULT_OK && data != null ? data.getData() : null;
            if (f == null) { nativeModZipPicked(""); return; }
            nativeModZipCopying();
            new Thread(() -> nativeModZipPicked(copyModZip(f)), "copy-mod").start();
            return;
        }
        if (requestCode == EXPORT_SAVES) {
            Uri f = resultCode == RESULT_OK && data != null ? data.getData() : null;
            String from = exportFrom;
            if (f == null || from == null) { nativeSavesExported(0); return; }
            new Thread(() -> {
                try (InputStream in = new java.io.FileInputStream(from); OutputStream o = getContentResolver().openOutputStream(f, "wt")) {
                    nativeSavesExported(copyStream(in, o) ? 1 : -1);
                } catch (Exception e) {
                    Log.e(TAG, "export saves: " + e);
                    nativeSavesExported(-1);
                }
            }, "export-saves").start();
            return;
        }
        if (requestCode != PICK_GAME_FOLDER) {
            super.onActivityResult(requestCode, resultCode, data);
            return;
        }
        Uri tree = resultCode == RESULT_OK && data != null ? data.getData() : null;
        if (tree != null) {
            try {  // (kept across restarts: a setup can be started later)
                getContentResolver().takePersistableUriPermission(tree, Intent.FLAG_GRANT_READ_URI_PERMISSION);
            } catch (SecurityException e) {
                Log.w(TAG, "folder permission not kept: " + e);
            }
        }
        nativeFolderPicked(tree != null ? tree.toString() : null);
    }

    private static final class Doc {
        final String id, name, mime;
        final long size;
        Doc(String id, String name, String mime, long size) { this.id = id; this.name = name; this.mime = mime; this.size = size; }
        boolean isDir() { return DocumentsContract.Document.MIME_TYPE_DIR.equals(mime); }
    }

    private List<Doc> children(Uri tree, String id) {
        List<Doc> out = new ArrayList<>();
        Uri u = DocumentsContract.buildChildDocumentsUriUsingTree(tree, id);
        String[] cols = {DocumentsContract.Document.COLUMN_DOCUMENT_ID, DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                         DocumentsContract.Document.COLUMN_MIME_TYPE, DocumentsContract.Document.COLUMN_SIZE};
        try (Cursor c = getContentResolver().query(u, cols, null, null, null)) {
            while (c != null && c.moveToNext())
                out.add(new Doc(c.getString(0), c.getString(1), c.getString(2), c.isNull(3) ? 0 : c.getLong(3)));
        }
        out.sort((a, b) -> a.name.compareTo(b.name));
        return out;
    }

    // A Mac's hidden files beside the game's: ._<name> (a file's metadata on a drive that isn't the Mac's own, such as an
    // SD card) and .DS_Store. Not the game's, so not copied: the seed generator read ._Lv07EagleTower.bntx as a dungeon.
    private static boolean macJunk(String name) { return name.startsWith("._") || name.equals(".DS_Store"); }

    private static Doc child(List<Doc> kids, String name) {
        for (Doc d : kids) if (d.name.equals(name)) return d;
        return null;
    }

    // As runtime/ui/launcher.mm find_game: exefs = the folder with main and main.npdm, romfs = the folder with
    // region_common, at most 4 levels down; game packages instead of files make it unusable.
    private boolean unusable;
    private void findGame(Uri tree, Doc dir, int depth, Doc[] found) {
        if (depth > 4 || (found[0] != null && found[1] != null)) return;
        List<Doc> kids = children(tree, dir.id);
        if (found[0] == null && child(kids, "main") != null && child(kids, "main.npdm") != null) found[0] = dir;
        Doc rc = child(kids, "region_common");
        if (found[1] == null && rc != null && rc.isDir()) found[1] = dir;
        for (Doc k : kids) {
            String n = k.name.toLowerCase();
            if (macJunk(k.name)) continue;
            if (n.endsWith(".xci") || n.endsWith(".nsp") || n.endsWith(".nca") || n.endsWith(".nsz") || n.endsWith(".xcz"))
                unusable = true;
        }
        for (Doc k : kids)
            if (k.isDir() && !k.name.startsWith(".") && !k.name.equals("region_common")) findGame(tree, k, depth + 1, found);
    }

    private long treeBytes(Uri tree, Doc dir) {
        long n = 0;
        for (Doc k : children(tree, dir.id)) n += macJunk(k.name) ? 0 : k.isDir() ? treeBytes(tree, k) : k.size;
        return n;
    }

    private long done, total;
    private boolean copyTree(Uri tree, Doc dir, File to) throws IOException {
        to.mkdirs();
        ContentResolver cr = getContentResolver();
        byte[] buf = new byte[1 << 20];
        for (Doc k : children(tree, dir.id)) {
            if (nativeImportCancelled()) return false;
            if (macJunk(k.name)) continue;
            File dst = new File(to, k.name);
            if (k.isDir()) {
                if (!copyTree(tree, k, dst)) return false;
                continue;
            }
            Uri u = DocumentsContract.buildDocumentUriUsingTree(tree, k.id);
            try (InputStream in = cr.openInputStream(u); OutputStream o = new FileOutputStream(dst)) {
                if (in == null) throw new IOException("can't open " + k.name);
                for (int r; (r = in.read(buf)) > 0; ) {
                    o.write(buf, 0, r);
                    done += r;
                }
            }
            nativeImportProgress(done, total);
        }
        return true;
    }

    // The setup's copy (its own thread): exefs and romfs from the picked folder into dst/exefs and dst/romfs.
    // 0 copied, 1 not found, 2 game packages instead of files, 3 copy failed, -1 cancelled (launcher.mm FAIL_*).
    public int importGameFiles(String uri, String dst) {
        try {
            Uri tree = Uri.parse(uri);
            Doc root = new Doc(DocumentsContract.getTreeDocumentId(tree), "", DocumentsContract.Document.MIME_TYPE_DIR, 0);
            Doc[] found = new Doc[2];
            unusable = false;
            findGame(tree, root, 0, found);
            if (found[0] == null || found[1] == null) return unusable ? 2 : 1;
            done = 0;
            total = treeBytes(tree, found[0]) + treeBytes(tree, found[1]);
            nativeImportProgress(0, total);
            if (!copyTree(tree, found[0], new File(dst, "exefs")) || !copyTree(tree, found[1], new File(dst, "romfs")))
                return -1;
            return 0;
        } catch (Exception e) {
            Log.e(TAG, "copying the game files: " + e);
            return 3;
        }
    }
}
