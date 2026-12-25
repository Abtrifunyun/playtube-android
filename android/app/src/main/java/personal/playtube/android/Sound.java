package personal.playtube.android;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.media.AudioAttributes;
import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.os.Handler;
import android.os.Looper;

final class Sound {

    private static AudioFocusRequest request;
    private static boolean focused;
    private static boolean listening;

    private static final BroadcastReceiver UNPLUGGED = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            if (AudioManager.ACTION_AUDIO_BECOMING_NOISY.equals(intent.getAction())) {
                PlaytubeActivity.tell("focus", "noisy", 0);
            }
        }
    };

    private Sound() {
    }

    static void hold(Context any) {
        Context context = any.getApplicationContext();
        if (request == null) {
            request = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                    .setAudioAttributes(new AudioAttributes.Builder()
                            .setUsage(AudioAttributes.USAGE_MEDIA)
                            .setContentType(AudioAttributes.CONTENT_TYPE_MOVIE)
                            .build())
                    .setOnAudioFocusChangeListener(change -> {
                        if (change == AudioManager.AUDIOFOCUS_LOSS) {
                            focused = false;
                            PlaytubeActivity.tell("focus", "loss", 0);
                        } else if (change == AudioManager.AUDIOFOCUS_LOSS_TRANSIENT) {
                            PlaytubeActivity.tell("focus", "pause", 0);
                        } else if (change == AudioManager.AUDIOFOCUS_GAIN) {
                            focused = true;
                            PlaytubeActivity.tell("focus", "gain", 0);
                        }
                    }, new Handler(Looper.getMainLooper()))
                    .build();
        }
        if (!focused) {
            focused = context.getSystemService(AudioManager.class).requestAudioFocus(request) == AudioManager.AUDIOFOCUS_REQUEST_GRANTED;
        }
        if (!listening) {
            context.registerReceiver(UNPLUGGED, new IntentFilter(AudioManager.ACTION_AUDIO_BECOMING_NOISY));
            listening = true;
        }
    }

    static void quiet(Context any) {
        if (listening) {
            any.getApplicationContext().unregisterReceiver(UNPLUGGED);
            listening = false;
        }
    }

    static void release(Context any) {
        quiet(any);
        if (request != null) {
            any.getApplicationContext().getSystemService(AudioManager.class).abandonAudioFocusRequest(request);
        }
        focused = false;
    }
}
