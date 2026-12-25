package personal.playtube.android;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.drawable.Icon;
import android.media.MediaMetadata;
import android.media.session.MediaSession;
import android.media.session.PlaybackState;
import android.os.Bundle;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import android.util.Log;

import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;

public class PlaybackService extends Service {

    static final int STOPPED = 0;
    static final int PAUSED = 1;
    static final int BUFFERING = 2;
    static final int PLAYING = 3;

    private static final String TAG = "Playtube";
    private static final String CHANNEL = "playback";
    private static final int NOTE = 7;
    private static final String ACTION = "personal.playtube.android.MEDIA";

    private static PlaybackService running;
    private static final Handler MAIN = new Handler(Looper.getMainLooper());

    private static String title = "";
    private static String channel = "";
    private static String artUrl = "";
    private static Bitmap art;
    private static double duration;
    private static double position;
    private static float speed = 1;
    private static boolean hasNext;
    private static boolean hasPrevious;
    private static int state = STOPPED;

    private MediaSession session;
    private PowerManager.WakeLock wake;
    private boolean inFront;

    static void describe(Context context, String newTitle, String newChannel, String url, double length) {
        title = newTitle;
        channel = newChannel;
        duration = length;
        if (!url.equals(artUrl)) {
            artUrl = url;
            art = null;
            loadArt(url);
        }
        if (running != null) {
            running.show();
        }
    }

    static void update(Context context, int newState, double at, float rate, double length, boolean next, boolean previous) {
        state = newState;
        position = at;
        speed = rate;
        duration = length;
        hasNext = next;
        hasPrevious = previous;
        if (state == STOPPED) {
            if (running != null) {
                running.finish();
            }
            return;
        }
        if (running == null) {
            if (state == PAUSED) {
                return;
            }
            try {
                context.startForegroundService(new Intent(context, PlaybackService.class));
            } catch (RuntimeException error) {
                Log.w(TAG, "playback service did not start: " + error.getMessage());
            }
            return;
        }
        running.show();
    }

    static boolean isPlaying() {
        return state == PLAYING || state == BUFFERING;
    }

    private static void loadArt(final String url) {
        if (!url.startsWith("https://")) {
            return;
        }
        new Thread(() -> {
            try {
                HttpURLConnection connection = (HttpURLConnection) new URL(url).openConnection();
                connection.setConnectTimeout(8000);
                connection.setReadTimeout(8000);
                try (InputStream in = connection.getInputStream()) {
                    final Bitmap picture = BitmapFactory.decodeStream(in);
                    MAIN.post(() -> {
                        if (url.equals(artUrl) && picture != null) {
                            art = picture;
                            if (running != null) {
                                running.show();
                            }
                        }
                    });
                }
            } catch (Exception error) {
                Log.i(TAG, "notification picture: " + error.getClass().getSimpleName());
            }
        }, "art").start();
    }

    @Override
    public void onCreate() {
        super.onCreate();
        running = this;
        NotificationManager notes = getSystemService(NotificationManager.class);
        NotificationChannel line = new NotificationChannel(CHANNEL, "Playback", NotificationManager.IMPORTANCE_LOW);
        line.setShowBadge(false);
        notes.createNotificationChannel(line);
        wake = getSystemService(PowerManager.class).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "playtube:playback");
        wake.setReferenceCounted(false);
        session = new MediaSession(this, "Playtube");
        session.setCallback(new MediaSession.Callback() {
            @Override
            public void onPlay() {
                PlaytubeActivity.tell("media", "play", 0);
            }

            @Override
            public void onPause() {
                PlaytubeActivity.tell("media", "pause", 0);
            }

            @Override
            public void onStop() {
                PlaytubeActivity.tell("media", "stop", 0);
            }

            @Override
            public void onSkipToNext() {
                PlaytubeActivity.tell("media", "next", 0);
            }

            @Override
            public void onSkipToPrevious() {
                PlaytubeActivity.tell("media", "previous", 0);
            }

            @Override
            public void onFastForward() {
                PlaytubeActivity.tell("media", "forward", 0);
            }

            @Override
            public void onRewind() {
                PlaytubeActivity.tell("media", "rewind", 0);
            }

            @Override
            public void onSeekTo(long at) {
                PlaytubeActivity.tell("media", "seek", at / 1000.0);
            }

            @Override
            public void onCustomAction(String action, Bundle extras) {
                PlaytubeActivity.tell("media", action, 0);
            }
        }, MAIN);
        session.setActive(true);
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent != null && ACTION.equals(intent.getAction())) {
            PlaytubeActivity.tell("media", String.valueOf(intent.getStringExtra("what")), 0);
        }
        show();
        if (state == STOPPED) {
            finish();
        }
        return START_NOT_STICKY;
    }

    private PendingIntent press(String what, int code) {
        Intent intent = new Intent(this, PlaybackService.class).setAction(ACTION).putExtra("what", what);
        return PendingIntent.getService(this, code, intent, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
    }

    private Notification.Action action(int icon, String name, String what, int code) {
        return new Notification.Action.Builder(Icon.createWithResource(this, icon), name, press(what, code)).build();
    }

    private void show() {
        final boolean playing = isPlaying();
        MediaMetadata.Builder data = new MediaMetadata.Builder()
                .putString(MediaMetadata.METADATA_KEY_TITLE, title)
                .putString(MediaMetadata.METADATA_KEY_ARTIST, channel);
        if (duration > 0) {
            data.putLong(MediaMetadata.METADATA_KEY_DURATION, (long) (duration * 1000));
        }
        if (art != null) {
            data.putBitmap(MediaMetadata.METADATA_KEY_ALBUM_ART, art);
        }
        session.setMetadata(data.build());
        long can = PlaybackState.ACTION_PLAY | PlaybackState.ACTION_PAUSE | PlaybackState.ACTION_PLAY_PAUSE
                | PlaybackState.ACTION_STOP | PlaybackState.ACTION_FAST_FORWARD | PlaybackState.ACTION_REWIND;
        if (duration > 0) {
            can |= PlaybackState.ACTION_SEEK_TO;
        }
        if (hasNext) {
            can |= PlaybackState.ACTION_SKIP_TO_NEXT;
        }
        if (hasPrevious) {
            can |= PlaybackState.ACTION_SKIP_TO_PREVIOUS;
        }
        int shown = state == PLAYING ? PlaybackState.STATE_PLAYING
                : state == BUFFERING ? PlaybackState.STATE_BUFFERING : PlaybackState.STATE_PAUSED;
        session.setPlaybackState(new PlaybackState.Builder()
                .setActions(can)
                .setState(shown, (long) (position * 1000), state == PLAYING ? speed : 0)
                .addCustomAction(new PlaybackState.CustomAction.Builder("stop", "Close", R.drawable.ic_close).build())
                .build());

        Intent open = new Intent(this, PlaytubeActivity.class).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP);
        Notification.Builder note = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.ic_note)
                .setContentTitle(title.isEmpty() ? "Playtube" : title)
                .setContentText(channel)
                .setLargeIcon(art)
                .setContentIntent(PendingIntent.getActivity(this, 1, open, PendingIntent.FLAG_IMMUTABLE))
                .setDeleteIntent(press("stop", 9))
                .setVisibility(Notification.VISIBILITY_PUBLIC)
                .setCategory(Notification.CATEGORY_TRANSPORT)
                .setOngoing(playing)
                .setShowWhen(false)
                .setOnlyAlertOnce(true);
        note.addAction(action(R.drawable.ic_previous, "Previous", "previous", 2));
        note.addAction(action(playing ? R.drawable.ic_pause : R.drawable.ic_play, playing ? "Pause" : "Play", "toggle", 3));
        note.addAction(action(R.drawable.ic_next, "Next", "next", 4));
        note.addAction(action(R.drawable.ic_close, "Close", "stop", 5));
        note.setStyle(new Notification.MediaStyle().setMediaSession(session.getSessionToken()).setShowActionsInCompactView(0, 1, 2));

        try {
            if (playing || !inFront) {
                startForeground(NOTE, note.build(), ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK);
                inFront = true;
            } else {
                getSystemService(NotificationManager.class).notify(NOTE, note.build());
            }
        } catch (RuntimeException error) {
            Log.w(TAG, "playback notification: " + error.getMessage());
        }

        MAIN.removeCallbacks(rest);
        if (!playing) {
            MAIN.postDelayed(rest, 45000);
        }
        if (playing) {
            wake.acquire(6 * 60 * 60 * 1000L);
            Sound.hold(this);
        } else {
            Sound.quiet(this);
        }
    }

    private final Runnable rest = () -> {
        if (isPlaying()) {
            return;
        }
        if (wake.isHeld()) {
            wake.release();
        }
        if (inFront) {
            stopForeground(STOP_FOREGROUND_DETACH);
            inFront = false;
        }
    };

    private void finish() {
        MAIN.removeCallbacks(rest);
        if (wake.isHeld()) {
            wake.release();
        }
        Sound.release(this);
        stopForeground(STOP_FOREGROUND_REMOVE);
        inFront = false;
        getSystemService(NotificationManager.class).cancel(NOTE);
        stopSelf();
    }

    @Override
    public void onTaskRemoved(Intent root) {
        PlaytubeActivity.tell("media", "stop", 0);
        finish();
    }

    @Override
    public void onDestroy() {
        MAIN.removeCallbacks(rest);
        if (wake.isHeld()) {
            wake.release();
        }
        session.setActive(false);
        session.release();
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
