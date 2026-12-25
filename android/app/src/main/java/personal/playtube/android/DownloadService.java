package personal.playtube.android;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.IBinder;
import android.os.PowerManager;
import android.util.Log;

public class DownloadService extends Service {

    private static final String CHANNEL = "downloads";
    private static final int NOTE = 8;

    private static DownloadService running;
    private static String title = "";
    private static int percent = -1;
    private static boolean wanted;

    private PowerManager.WakeLock wake;

    static void update(Context context, String name, int done) {
        title = name;
        percent = done;
        wanted = done >= 0;
        if (!wanted) {
            if (running != null) {
                running.finish();
            }
            return;
        }
        if (running != null) {
            running.show();
            return;
        }
        try {
            context.startForegroundService(new Intent(context, DownloadService.class));
        } catch (RuntimeException error) {
            Log.w("Playtube", "download service did not start: " + error.getMessage());
        }
    }

    @Override
    public void onCreate() {
        super.onCreate();
        running = this;
        NotificationChannel line = new NotificationChannel(CHANNEL, "Downloads", NotificationManager.IMPORTANCE_LOW);
        line.setShowBadge(false);
        getSystemService(NotificationManager.class).createNotificationChannel(line);
        wake = getSystemService(PowerManager.class).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "playtube:download");
        wake.setReferenceCounted(false);
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        show();
        if (!wanted) {
            finish();
        }
        return START_NOT_STICKY;
    }

    private void show() {
        Intent open = new Intent(this, PlaytubeActivity.class).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP);
        Notification note = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.ic_save)
                .setContentTitle(title)
                .setContentText(percent > 0 ? percent + "%" : "Downloading")
                .setProgress(100, Math.max(0, percent), percent <= 0)
                .setContentIntent(PendingIntent.getActivity(this, 2, open, PendingIntent.FLAG_IMMUTABLE))
                .setOngoing(true)
                .setOnlyAlertOnce(true)
                .setShowWhen(false)
                .build();
        try {
            startForeground(NOTE, note, ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC);
        } catch (RuntimeException error) {
            Log.w("Playtube", "download notification: " + error.getMessage());
        }
        wake.acquire(30 * 60 * 1000L);
    }

    private void finish() {
        if (wake.isHeld()) {
            wake.release();
        }
        stopForeground(STOP_FOREGROUND_REMOVE);
        stopSelf();
    }

    @Override
    public void onTimeout(int startId, int type) {
        finish();
    }

    @Override
    public void onDestroy() {
        if (wake.isHeld()) {
            wake.release();
        }
        if (running == this) {
            running = null;
        }
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
