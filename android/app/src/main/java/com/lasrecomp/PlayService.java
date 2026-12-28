package com.lasrecomp;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.IBinder;
import android.os.PowerManager;
import android.util.Log;

// While the app is open, a foreground service: the game takes a few GB, so a trip to the home screen made the process
// the first one Android (and some makers' background app killers) ended, and coming back started over at the start
// screen. As a foreground service the process stays "perceptible" and the game waits paused where it was (nothing
// runs in the background). Started by LASRecompActivity whenever it's in front (only a visible app may start one),
// ended with it. Nothing runs in here: it only keeps the process alive.
// The setup (copying the game files, building the game code, preparing shaders) does go on in the background, on its own
// thread. Nothing kept the phone awake for it: with the screen off on battery the CPU may sleep, and the setup with it
// (issue #1182). A wake lock is held while it runs.
// From Nycolazs's LASRecomp-Android-Plus via mamcjr's LASRecompAndroid (both MIT).
public class PlayService extends Service {
    private static final String CHANNEL = "play";
    private static final int ID = 4201;
    private static final long SETUP_MAX_MS = 2 * 60 * 60 * 1000L;  // (a cap: well past the slowest phone's setup)
    private static PowerManager.WakeLock awake;

    static void start(Context c) {
        try {
            c.startForegroundService(new Intent(c, PlayService.class));
        } catch (Exception e) {  // (not allowed right now: the game runs on, only less protected in the background)
            Log.w("LASRecomp", "play service: " + e);
        }
    }

    // The setup runs (on) or has ended, from its own thread
    static synchronized void setup(Context c, boolean on) {
        try {
            if (on) {
                if (awake == null) {
                    awake = c.getSystemService(PowerManager.class).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "LASRecomp:setup");
                    awake.setReferenceCounted(false);
                }
                awake.acquire(SETUP_MAX_MS);
            } else if (awake != null) {
                awake.release();
            }
        } catch (Exception e) {  // (the setup runs on, only not with the screen off)
            Log.w("LASRecomp", "setup wake lock: " + e);
        }
    }

    static void stop(Context c) {
        setup(c, false);
        c.stopService(new Intent(c, PlayService.class));
    }

    @Override
    public void onCreate() {
        super.onCreate();
        NotificationChannel ch = new NotificationChannel(CHANNEL, "Game session", NotificationManager.IMPORTANCE_MIN);
        ch.setShowBadge(false);
        getSystemService(NotificationManager.class).createNotificationChannel(ch);
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        Intent open = new Intent(this, LASRecompActivity.class).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP);
        PendingIntent pi = PendingIntent.getActivity(this, 1, open, PendingIntent.FLAG_IMMUTABLE);
        Notification n = new Notification.Builder(this, CHANNEL)
            .setSmallIcon(android.R.drawable.ic_media_pause)
            .setContentTitle("LAS Recomp is open")
            .setContentText("The game waits paused where you left it.")
            .setOngoing(true)
            .setContentIntent(pi)
            .build();
        try {
            if (Build.VERSION.SDK_INT >= 34) startForeground(ID, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
            else startForeground(ID, n);
        } catch (Exception e) {
            Log.w("LASRecomp", "play service foreground: " + e);
            stopSelf();
        }
        return START_NOT_STICKY;  // (the game lives in the app's process: nothing to restart without it)
    }

    @Override
    public void onDestroy() {
        stopForeground(STOP_FOREGROUND_REMOVE);
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) { return null; }
}
