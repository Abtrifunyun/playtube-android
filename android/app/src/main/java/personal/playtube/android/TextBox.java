package personal.playtube.android;

import android.app.Activity;
import android.app.Dialog;
import android.graphics.Color;
import android.graphics.Insets;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.GradientDrawable;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.widget.EditText;
import android.widget.ImageButton;
import android.widget.LinearLayout;
import android.widget.TextView;

final class TextBox {

    private static Dialog open;
    private static EditText field;
    private static boolean answered;
    private static boolean quiet;

    private TextBox() {
    }

    private static int dp(Activity activity, float value) {
        return Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, value, activity.getResources().getDisplayMetrics()));
    }

    static void close() {
        if (open != null) {
            quiet = true;
            open.dismiss();
            quiet = false;
            open = null;
            field = null;
        }
    }

    static void setText(String text) {
        if (field != null) {
            field.setText(text);
            field.setSelection(field.length());
        }
    }

    static void search(Activity activity, String text, String hint, int height, boolean light) {
        close();
        final Dialog dialog = new Dialog(activity, android.R.style.Theme_Translucent_NoTitleBar);
        final int ink = light ? 0xFF0F0F0F : 0xFFF4F4F6;
        LinearLayout row = new LinearLayout(activity);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setBackgroundColor(light ? Color.WHITE : 0xFF0F0F0F);
        row.setPadding(dp(activity, 4), 0, dp(activity, 6), 0);

        ImageButton back = button(activity, R.drawable.ic_back, ink);
        back.setOnClickListener(view -> dialog.cancel());
        row.addView(back, new LinearLayout.LayoutParams(dp(activity, 46), ViewGroup.LayoutParams.MATCH_PARENT));

        EditText edit = new EditText(activity);
        edit.setSingleLine(true);
        edit.setText(text);
        edit.setHint(hint);
        edit.setTextColor(ink);
        edit.setHintTextColor(0xFF8A8A90);
        edit.setTextSize(TypedValue.COMPLEX_UNIT_DIP, 17);
        edit.setImeOptions(EditorInfo.IME_ACTION_SEARCH | EditorInfo.IME_FLAG_NO_FULLSCREEN);
        edit.setInputType(InputType.TYPE_CLASS_TEXT);
        edit.setSelectAllOnFocus(true);
        GradientDrawable plate = new GradientDrawable();
        plate.setColor(light ? 0xFFF0F0F0 : 0xFF272729);
        plate.setCornerRadius(dp(activity, 22));
        edit.setBackground(plate);
        edit.setPadding(dp(activity, 16), 0, dp(activity, 16), 0);
        row.addView(edit, new LinearLayout.LayoutParams(0, dp(activity, 42), 1));

        ImageButton clear = button(activity, R.drawable.ic_close, ink);
        clear.setOnClickListener(view -> edit.setText(""));
        clear.setVisibility(text.isEmpty() ? View.GONE : View.VISIBLE);
        row.addView(clear, new LinearLayout.LayoutParams(dp(activity, 42), ViewGroup.LayoutParams.MATCH_PARENT));
        ImageButton mic = button(activity, R.drawable.ic_mic, ink);
        mic.setOnClickListener(view -> PlaytubeActivity.voice());
        row.addView(mic, new LinearLayout.LayoutParams(dp(activity, 42), ViewGroup.LayoutParams.MATCH_PARENT));

        edit.addTextChangedListener(new TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence s, int start, int count, int after) {
            }

            @Override
            public void onTextChanged(CharSequence s, int start, int before, int count) {
            }

            @Override
            public void afterTextChanged(Editable s) {
                clear.setVisibility(s.length() == 0 ? View.GONE : View.VISIBLE);
                PlaytubeActivity.tell("typing", s.toString(), 0);
            }
        });
        edit.setOnEditorActionListener((view, action, event) -> {
            if (action == EditorInfo.IME_ACTION_SEARCH || action == EditorInfo.IME_ACTION_DONE
                    || (event != null && event.getKeyCode() == KeyEvent.KEYCODE_ENTER && event.getAction() == KeyEvent.ACTION_DOWN)) {
                answered = true;
                PlaytubeActivity.tell("edited", edit.getText().toString().trim(), 1);
                close();
                return true;
            }
            return false;
        });
        answered = false;
        dialog.setContentView(row);
        dialog.setCanceledOnTouchOutside(false);
        dialog.setOnCancelListener(view -> {
            if (!answered && !quiet) {
                PlaytubeActivity.tell("edited", "", 0);
            }
            open = null;
            field = null;
        });
        Window window = dialog.getWindow();
        window.setGravity(Gravity.TOP);
        window.setLayout(ViewGroup.LayoutParams.MATCH_PARENT, height);
        window.addFlags(WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL);
        window.clearFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
        window.setWindowAnimations(0);
        window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE | WindowManager.LayoutParams.SOFT_INPUT_ADJUST_NOTHING);
        window.setDecorFitsSystemWindows(false);
        window.setStatusBarColor(Color.TRANSPARENT);
        window.setNavigationBarColor(Color.TRANSPARENT);
        Insets edges = Insets.NONE;
        WindowInsets all = activity.getWindow().getDecorView().getRootWindowInsets();
        if (all != null) {
            edges = all.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
        }
        row.setPadding(edges.left + dp(activity, 4), 0, edges.right + dp(activity, 6), 0);
        WindowManager.LayoutParams place = window.getAttributes();
        place.setFitInsetsTypes(0);
        place.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
        place.y = edges.top;
        window.setAttributes(place);
        open = dialog;
        field = edit;
        dialog.show();
        edit.requestFocus();
    }

    static void write(Activity activity, String text, String title, String hint, boolean many, boolean light) {
        close();
        final Dialog dialog = new Dialog(activity, android.R.style.Theme_Translucent_NoTitleBar);
        final int ink = light ? 0xFF0F0F0F : 0xFFF4F4F6;
        LinearLayout column = new LinearLayout(activity);
        column.setOrientation(LinearLayout.VERTICAL);
        GradientDrawable plate = new GradientDrawable();
        plate.setColor(light ? Color.WHITE : 0xFF232325);
        final float round = dp(activity, 18);
        plate.setCornerRadii(new float[] {round, round, round, round, 0, 0, 0, 0});
        column.setBackground(plate);
        column.setPadding(dp(activity, 18), dp(activity, 14), dp(activity, 10), dp(activity, 12));
        TextView heading = new TextView(activity);
        heading.setText(title);
        heading.setTextColor(ink);
        heading.setTextSize(TypedValue.COMPLEX_UNIT_DIP, 16);
        column.addView(heading);
        LinearLayout row = new LinearLayout(activity);
        row.setGravity(Gravity.CENTER_VERTICAL);
        EditText edit = new EditText(activity);
        edit.setText(text);
        edit.setHint(hint);
        edit.setTextColor(ink);
        edit.setHintTextColor(0xFF8A8A90);
        edit.setTextSize(TypedValue.COMPLEX_UNIT_DIP, 16);
        edit.setBackgroundColor(Color.TRANSPARENT);
        edit.setPadding(0, dp(activity, 10), 0, dp(activity, 10));
        edit.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES | (many ? InputType.TYPE_TEXT_FLAG_MULTI_LINE : 0));
        edit.setImeOptions((many ? EditorInfo.IME_ACTION_NONE : EditorInfo.IME_ACTION_DONE) | EditorInfo.IME_FLAG_NO_FULLSCREEN);
        edit.setMaxLines(many ? 6 : 1);
        edit.setSingleLine(!many);
        row.addView(edit, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        ImageButton send = button(activity, R.drawable.ic_send, ink);
        row.addView(send, new LinearLayout.LayoutParams(dp(activity, 52), dp(activity, 48)));
        column.addView(row);
        final Runnable accept = () -> {
            answered = true;
            PlaytubeActivity.tell("written", edit.getText().toString().trim(), 1);
            close();
        };
        send.setOnClickListener(view -> accept.run());
        edit.setOnEditorActionListener((view, action, event) -> {
            if (!many && (action == EditorInfo.IME_ACTION_DONE || event != null)) {
                accept.run();
                return true;
            }
            return false;
        });
        answered = false;
        dialog.setContentView(column);
        dialog.setCanceledOnTouchOutside(true);
        dialog.setOnCancelListener(view -> {
            if (!answered && !quiet) {
                PlaytubeActivity.tell("written", "", 0);
            }
            open = null;
            field = null;
        });
        Window window = dialog.getWindow();
        window.setGravity(Gravity.BOTTOM);
        window.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
        window.setLayout(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        window.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
        window.setDimAmount(0.5f);
        window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE | WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
        WindowManager.LayoutParams place = window.getAttributes();
        place.setFitInsetsTypes(WindowInsets.Type.systemBars() | WindowInsets.Type.ime());
        window.setAttributes(place);
        open = dialog;
        field = edit;
        dialog.show();
        edit.setSelection(edit.length());
        edit.requestFocus();
    }

    private static ImageButton button(Activity activity, int icon, int ink) {
        ImageButton button = new ImageButton(activity);
        button.setImageResource(icon);
        button.setColorFilter(ink);
        button.setBackgroundColor(Color.TRANSPARENT);
        return button;
    }
}
