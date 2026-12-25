package personal.playtube.android;

import android.app.PendingIntent;
import android.app.PictureInPictureParams;
import android.app.RemoteAction;
import android.content.ActivityNotFoundException;
import android.content.BroadcastReceiver;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.ActivityInfo;
import android.content.res.Configuration;
import android.graphics.Color;
import android.graphics.Insets;
import android.graphics.drawable.Icon;
import android.net.ConnectivityManager;
import android.net.NetworkCapabilities;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.speech.RecognizerIntent;
import android.util.Log;
import android.util.Rational;
import android.view.HapticFeedbackConstants;
import android.view.OrientationEventListener;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;

import org.libsdl.app.SDLActivity;

import java.nio.charset.StandardCharsets;
import java.util.ArrayList;

public class PlaytubeActivity extends SDLActivity {

    private static final String TAG = "Playtube";
    private static final int VOICE = 71;
    private static final int NOTIFY = 72;
    private static final String PIP_ACTION = "personal.playtube.android.PIP";

    private static PlaytubeActivity current;
    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static boolean loaded;

    private OrientationEventListener turning;
    private int forced = ActivityInfo.SCREEN_ORIENTATION_FULL_USER;
    private boolean barsShown = true;
    private boolean barsLight;
    private boolean autoPip = true;
    private boolean stopped;
    private boolean askedToNotify;
    private int shapeWidth = 16;
    private int shapeHeight = 9;
    private String lastInsets = "";

    static native void nativeMessage(byte[] name, byte[] text, byte[] extra, double number);

    static void tell(String name, String text, double number) {
        if (!loaded) {
            return;
        }
        nativeMessage(name.getBytes(StandardCharsets.UTF_8), text.getBytes(StandardCharsets.UTF_8), new byte[0], number);
    }

    private static String text(byte[] bytes) {
        return new String(bytes, StandardCharsets.UTF_8);
    }

    static void command(byte[] name, byte[] text, byte[] extra, double number) {
        final String what = text(name);
        final String value = text(text);
        final String more = text(extra);
        MAIN.post(() -> {
            PlaytubeActivity activity = current;
            if (activity == null) {
                return;
            }
            try {
                activity.run(what, value, more, number);
            } catch (RuntimeException error) {
                Log.w(TAG, "command " + what + ": " + error);
            }
        });
    }

    static byte[] ask(byte[] name, byte[] text) {
        final PlaytubeActivity activity = current;
        String answer = "";
        if (activity != null) {
            switch (text(name)) {
                case "network":
                    answer = activity.network();
                    break;
                case "language":
                    answer = java.util.Locale.getDefault().getLanguage();
                    break;
                case "version":
                    answer = activity.version();
                    break;
                case "look":
                    answer = (activity.getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK)
                            == Configuration.UI_MODE_NIGHT_YES ? "dark" : "light";
                    break;
                default:
                    break;
            }
        }
        return answer.getBytes(StandardCharsets.UTF_8);
    }

    private String version() {
        try {
            return getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
        } catch (android.content.pm.PackageManager.NameNotFoundException error) {
            return "";
        }
    }

    private String network() {
        ConnectivityManager manager = getSystemService(ConnectivityManager.class);
        NetworkCapabilities now = manager.getNetworkCapabilities(manager.getActiveNetwork());
        if (now == null) {
            return "none";
        }
        return now.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_METERED) ? "free" : "metered";
    }

    @Override
    protected String[] getLibraries() {
        return new String[] {"SDL2", "main"};
    }

    @Override
    public void loadLibraries() {
        super.loadLibraries();
        loaded = true;
    }

    @Override
    public void setOrientationBis(int w, int h, boolean resizable, String hint) {
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        current = this;
        super.onCreate(savedInstanceState);
        Window window = getWindow();
        window.setNavigationBarColor(Color.TRANSPARENT);
        window.setStatusBarColor(Color.TRANSPARENT);
        window.setNavigationBarContrastEnforced(false);
        window.setStatusBarContrastEnforced(false);
        window.setDecorFitsSystemWindows(false);
        WindowManager.LayoutParams place = window.getAttributes();
        place.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
        window.setAttributes(place);
        if (mSurface != null) {
            mSurface.setDefaultFocusHighlightEnabled(false);
        }
        if (mLayout != null) {
            mLayout.setDefaultFocusHighlightEnabled(false);
        }
        window.getDecorView().setOnApplyWindowInsetsListener((view, insets) -> {
            sendInsets(insets);
            return view.onApplyWindowInsets(insets);
        });
        turning = new OrientationEventListener(this) {
            @Override
            public void onOrientationChanged(int angle) {
                if (angle == ORIENTATION_UNKNOWN || forced == ActivityInfo.SCREEN_ORIENTATION_FULL_USER) {
                    return;
                }
                if (Settings.System.getInt(getContentResolver(), Settings.System.ACCELEROMETER_ROTATION, 0) == 0) {
                    return;
                }
                boolean sideways = (angle > 65 && angle < 115) || (angle > 245 && angle < 295);
                boolean upright = angle < 25 || angle > 335;
                if ((forced == ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE && sideways)
                        || (forced == ActivityInfo.SCREEN_ORIENTATION_SENSOR_PORTRAIT && upright)) {
                    turn(ActivityInfo.SCREEN_ORIENTATION_FULL_USER);
                }
            }
        };
        registerReceiver(pipButtons, new IntentFilter(PIP_ACTION), Context.RECEIVER_NOT_EXPORTED);
        take(getIntent());
    }

    private final BroadcastReceiver pipButtons = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            tell("media", String.valueOf(intent.getStringExtra("what")), 0);
        }
    };

    private void sendInsets(WindowInsets insets) {
        Insets all = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
        String line = all.left + "," + all.top + "," + all.right + "," + all.bottom;
        if (!line.equals(lastInsets) && loaded) {
            lastInsets = line;
            tell("insets", line, 0);
        }
    }

    private void take(Intent intent) {
        if (intent == null) {
            return;
        }
        String link = "";
        if (Intent.ACTION_VIEW.equals(intent.getAction()) && intent.getData() != null) {
            Uri data = intent.getData();
            link = "playtube".equals(data.getScheme()) ? "tab:" + data.getLastPathSegment() : data.toString();
        } else if (Intent.ACTION_SEND.equals(intent.getAction())) {
            String shared = intent.getStringExtra(Intent.EXTRA_TEXT);
            link = shared == null ? "" : shared;
        }
        if (!link.isEmpty()) {
            tell("link", link, 0);
        }
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        take(intent);
    }

    private void run(String what, String text, String extra, double number) {
        switch (what) {
            case "haptic":
                getWindow().getDecorView().performHapticFeedback(HapticFeedbackConstants.CONTEXT_CLICK);
                break;
            case "bars":
                barsShown = number > 0;
                barsLight = text.equals("light");
                applyBars();
                break;
            case "orientation":
                if (text.equals("landscape")) {
                    turn(ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
                } else if (text.equals("portrait")) {
                    turn(ActivityInfo.SCREEN_ORIENTATION_SENSOR_PORTRAIT);
                } else {
                    turn(ActivityInfo.SCREEN_ORIENTATION_FULL_USER);
                }
                break;
            case "share": {
                Intent send = new Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_TEXT, text);
                if (!extra.isEmpty()) {
                    send.putExtra(Intent.EXTRA_SUBJECT, extra);
                    send.putExtra(Intent.EXTRA_TITLE, extra);
                }
                startActivity(Intent.createChooser(send, null));
                break;
            }
            case "open":
                open(text);
                break;
            case "copy":
                getSystemService(ClipboardManager.class).setPrimaryClip(ClipData.newPlainText("Playtube", text));
                break;
            case "media": {
                String[] parts = extra.split("\n", -1);
                PlaybackService.describe(this, text, parts[0], parts.length > 1 ? parts[1] : "", number);
                break;
            }
            case "playback": {
                String[] parts = extra.split("\n", -1);
                int state = text.equals("playing") ? PlaybackService.PLAYING
                        : text.equals("buffering") ? PlaybackService.BUFFERING
                        : text.equals("paused") ? PlaybackService.PAUSED : PlaybackService.STOPPED;
                float speed = parts.length > 3 ? Float.parseFloat(parts[0]) : 1;
                double length = parts.length > 3 ? Double.parseDouble(parts[1]) : 0;
                boolean next = parts.length > 3 && parts[2].equals("1");
                boolean previous = parts.length > 3 && parts[3].equals("1");
                PlaybackService.update(this, state, number, speed, length, next, previous);
                if (state == PlaybackService.PLAYING && !askedToNotify) {
                    askedToNotify = true;
                    askToNotify();
                }
                applyPip();
                break;
            }
            case "shape": {
                int cut = text.indexOf(':');
                shapeWidth = Integer.parseInt(text.substring(0, cut));
                shapeHeight = Integer.parseInt(text.substring(cut + 1));
                applyPip();
                break;
            }
            case "autopip":
                autoPip = number > 0;
                applyPip();
                break;
            case "pip":
                enterPictureInPictureMode(pip());
                break;
            case "edit":
                TextBox.search(this, text, extra, windowPixels(number), barsLight);
                break;
            case "edittext":
                TextBox.setText(text);
                break;
            case "editclose":
                TextBox.close();
                break;
            case "prompt":
            case "write": {
                String[] parts = extra.split("\n", -1);
                TextBox.write(this, text, parts[0], parts.length > 1 ? parts[1] : "", what.equals("write"), barsLight);
                break;
            }
            case "voice":
                voice();
                break;
            case "sound":
                if (number > 0) {
                    Sound.hold(this);
                } else {
                    Sound.release(this);
                }
                break;
            case "download":
                DownloadService.update(this, text, (int) number);
                break;
            default:
                Log.w(TAG, "unknown command " + what);
                break;
        }
    }

    private int windowPixels(double surface) {
        View view = mSurface != null ? mSurface : getWindow().getDecorView();
        int side = Math.min(view.getWidth(), view.getHeight());
        double scale = side > 1080 ? side / 1080.0 : 1;
        return (int) Math.round(surface * scale);
    }

    private void askToNotify() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU
                && checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS) != android.content.pm.PackageManager.PERMISSION_GRANTED
                && !getPreferences(MODE_PRIVATE).getBoolean("asked", false)) {
            getPreferences(MODE_PRIVATE).edit().putBoolean("asked", true).apply();
            requestPermissions(new String[] {android.Manifest.permission.POST_NOTIFICATIONS}, NOTIFY);
        }
    }

    private void turn(int wanted) {
        forced = wanted;
        setRequestedOrientation(wanted);
        if (wanted == ActivityInfo.SCREEN_ORIENTATION_FULL_USER) {
            turning.disable();
        } else {
            turning.enable();
        }
    }

    private void applyBars() {
        Window window = getWindow();
        window.clearFlags(WindowManager.LayoutParams.FLAG_FORCE_NOT_FULLSCREEN | WindowManager.LayoutParams.FLAG_FULLSCREEN);
        WindowInsetsController controller = window.getInsetsController();
        if (controller == null) {
            return;
        }
        controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        int ink = WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS | WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS;
        controller.setSystemBarsAppearance(barsLight ? ink : 0, ink);
        if (barsShown) {
            controller.show(WindowInsets.Type.systemBars());
        } else {
            controller.hide(WindowInsets.Type.systemBars());
        }
    }

    private void open(String url) {
        if (url.equals("cast:")) {
            for (Intent intent : new Intent[] {new Intent("com.samsung.wfd.LAUNCH_WFD_PICKER_DLG"), new Intent(Settings.ACTION_CAST_SETTINGS)}) {
                try {
                    startActivity(intent);
                    return;
                } catch (ActivityNotFoundException | SecurityException error) {
                    Log.i(TAG, "cast screen: " + error.getClass().getSimpleName());
                }
            }
            tell("toast", "No screen sharing on this phone", 0);
            return;
        }
        Intent view = new Intent(Intent.ACTION_VIEW, Uri.parse(url)).addCategory(Intent.CATEGORY_BROWSABLE);
        Intent browser = Intent.makeMainSelectorActivity(Intent.ACTION_MAIN, Intent.CATEGORY_APP_BROWSER);
        browser.setData(Uri.parse(url));
        try {
            startActivity(browser);
        } catch (ActivityNotFoundException error) {
            try {
                startActivity(view);
            } catch (ActivityNotFoundException none) {
                tell("toast", "Nothing can open this link", 0);
            }
        }
    }

    static void voice() {
        PlaytubeActivity activity = current;
        if (activity == null) {
            return;
        }
        Intent listen = new Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH)
                .putExtra(RecognizerIntent.EXTRA_LANGUAGE_MODEL, RecognizerIntent.LANGUAGE_MODEL_WEB_SEARCH)
                .putExtra(RecognizerIntent.EXTRA_PROMPT, "Search YouTube");
        try {
            activity.startActivityForResult(listen, VOICE);
        } catch (ActivityNotFoundException error) {
            tell("toast", "No voice input on this phone", 0);
        }
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == VOICE && result == RESULT_OK && data != null) {
            ArrayList<String> words = data.getStringArrayListExtra(RecognizerIntent.EXTRA_RESULTS);
            if (words != null && !words.isEmpty()) {
                TextBox.close();
                tell("voice", words.get(0), 0);
            }
        }
    }

    private RemoteAction pipAction(int icon, String name, String what, int code) {
        Intent intent = new Intent(PIP_ACTION).setPackage(getPackageName()).putExtra("what", what);
        PendingIntent press = PendingIntent.getBroadcast(this, code, intent, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        return new RemoteAction(Icon.createWithResource(this, icon), name, name, press);
    }

    private PictureInPictureParams pip() {
        boolean playing = PlaybackService.isPlaying();
        ArrayList<RemoteAction> buttons = new ArrayList<>();
        buttons.add(pipAction(R.drawable.ic_rewind, "Back 10 seconds", "rewind", 31));
        buttons.add(pipAction(playing ? R.drawable.ic_pause : R.drawable.ic_play, playing ? "Pause" : "Play", "toggle", 32));
        buttons.add(pipAction(R.drawable.ic_next, "Next", "next", 33));
        PictureInPictureParams.Builder params = new PictureInPictureParams.Builder()
                .setAspectRatio(new Rational(shapeWidth, shapeHeight))
                .setActions(buttons);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            params.setAutoEnterEnabled(autoPip && playing);
            params.setSeamlessResizeEnabled(true);
        }
        return params.build();
    }

    private void applyPip() {
        try {
            setPictureInPictureParams(pip());
        } catch (RuntimeException error) {
            Log.w(TAG, "pop-out: " + error.getMessage());
        }
    }

    @Override
    public void onPictureInPictureModeChanged(boolean inside, Configuration config) {
        super.onPictureInPictureModeChanged(inside, config);
        tell("pip", "", inside ? 1 : 0);
        if (!inside) {
            MAIN.postDelayed(() -> {
                if (stopped) {
                    tell("media", "pause", 0);
                }
            }, 300);
        }
    }

    @Override
    public void onConfigurationChanged(Configuration config) {
        super.onConfigurationChanged(config);
        tell("look", "", 0);
    }

    @Override
    protected void onStart() {
        stopped = false;
        super.onStart();
    }

    @Override
    protected void onStop() {
        stopped = true;
        super.onStop();
    }

    @Override
    protected void onResume() {
        super.onResume();
        applyBars();
        View decor = getWindow().getDecorView();
        decor.requestApplyInsets();
    }

    @Override
    protected void onDestroy() {
        TextBox.close();
        turning.disable();
        unregisterReceiver(pipButtons);
        PlaybackService.update(this, PlaybackService.STOPPED, 0, 1, 0, false, false);
        final boolean relaunching = isChangingConfigurations();
        current = null;
        super.onDestroy();
        if (relaunching) {
            Intent intent = getPackageManager().getLaunchIntentForPackage(getPackageName());
            if (intent != null) {
                intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
                startActivity(intent);
            }
        }
        System.exit(0);
    }
}
