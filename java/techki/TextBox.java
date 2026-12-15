package techki;

import android.app.Activity;
import android.content.Context;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.view.KeyEvent;
import android.view.ViewGroup;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.TextView;
import java.lang.reflect.Field;
import java.util.Map;

/**
 * A text box nobody sees: the input method the user picked in the system's settings types into it, and TechKi's menu
 * shows what is typed. An ordinary text box, so the system does not swap in its "secure" keyboard for passwords.
 * Built into a dex by tools/build_dex.sh and loaded from memory by src/game/TextBox.cpp.
 */
public final class TextBox implements Runnable, TextWatcher, TextView.OnEditorActionListener {
  /** The whole text, after each change the input method makes. */
  static native void changed(String text);
  /** Enter or "done" on the input method. */
  static native void done();

  private static final int OPEN = 0, PUT = 1, CLOSE = 2, FOCUS = 3;
  private static final int NO_FULLSCREEN = 0x02000000, NO_EXTRACT_UI = 0x10000000;

  private static volatile Activity sActivity;
  private static EditText sEdit; // the UI thread's
  private static boolean sQuiet; // the text is being set from TechKi's side

  private final int mOp;
  private final Activity mActivity;
  private final String mText;

  private TextBox(int op, Activity activity, String text) {
    mOp = op;
    mActivity = activity;
    mText = text;
  }

  /** Opens the input method on the text (false: no activity found). */
  public static boolean show(String text) {
    Activity a = findActivity();
    if (a == null) return false;
    a.runOnUiThread(new TextBox(OPEN, a, text));
    return true;
  }

  /** The text changed on TechKi's side (its delete and clear buttons). */
  public static void set(String text) {
    Activity a = sActivity;
    if (a != null) a.runOnUiThread(new TextBox(PUT, a, text));
  }

  /** Shuts the input method and takes the box away. */
  public static void hide() {
    Activity a = sActivity;
    if (a != null) a.runOnUiThread(new TextBox(CLOSE, a, null));
  }

  @Override
  public void run() {
    try {
      switch (mOp) {
      case OPEN: open(); break;
      case PUT: put(mText); break;
      case CLOSE: close(); break;
      case FOCUS: focus(); break;
      default: break;
      }
    } catch (Throwable ignored) {
      // A failure here must not take the game down.
    }
  }

  private void open() {
    if (sEdit != null && sActivity != mActivity) close();
    if (sEdit == null) {
      EditText e = new EditText(mActivity);
      e.setInputType(InputType.TYPE_CLASS_TEXT);
      e.setImeOptions(EditorInfo.IME_ACTION_DONE | NO_FULLSCREEN | NO_EXTRACT_UI);
      e.setSingleLine(true);
      e.setAlpha(0f);
      e.setBackgroundDrawable(null);
      e.setTextColor(0);
      e.setCursorVisible(false);
      e.addTextChangedListener(this);
      e.setOnEditorActionListener(this);
      mActivity.addContentView(e, new ViewGroup.LayoutParams(1, 1));
      sEdit = e;
      sActivity = mActivity;
    }
    put(mText);
    sEdit.post(new TextBox(FOCUS, mActivity, null)); // once it is in the window
  }

  private void focus() {
    EditText e = sEdit;
    if (e == null) return;
    e.setFocusable(true);
    e.setFocusableInTouchMode(true);
    e.requestFocus();
    InputMethodManager imm = (InputMethodManager) mActivity.getSystemService(Context.INPUT_METHOD_SERVICE);
    if (imm != null && !imm.showSoftInput(e, 0)) imm.showSoftInput(e, InputMethodManager.SHOW_FORCED);
  }

  private static void put(String text) {
    EditText e = sEdit;
    if (e == null || text == null || text.equals(e.getText().toString())) return;
    sQuiet = true;
    try {
      e.setText(text);
      e.setSelection(e.length());
    } finally {
      sQuiet = false;
    }
  }

  private void close() {
    EditText e = sEdit;
    if (e == null) return;
    sEdit = null;
    InputMethodManager imm = (InputMethodManager) mActivity.getSystemService(Context.INPUT_METHOD_SERVICE);
    if (imm != null) imm.hideSoftInputFromWindow(e.getWindowToken(), 0);
    e.clearFocus();
    if (e.getParent() instanceof ViewGroup) ((ViewGroup) e.getParent()).removeView(e);
  }

  @Override
  public void beforeTextChanged(CharSequence s, int start, int count, int after) {}

  @Override
  public void onTextChanged(CharSequence s, int start, int before, int count) {}

  @Override
  public void afterTextChanged(Editable s) {
    if (!sQuiet) changed(s.toString());
  }

  @Override
  public boolean onEditorAction(TextView v, int actionId, KeyEvent event) {
    if (actionId == EditorInfo.IME_ACTION_DONE || actionId == EditorInfo.IME_NULL) {
      if (event == null || event.getAction() == KeyEvent.ACTION_DOWN) done();
      return true;
    }
    return false;
  }

  /** The activity in front: the one the game runs in. */
  private static Activity findActivity() {
    try {
      Class<?> at = Class.forName("android.app.ActivityThread");
      Object thread = at.getMethod("currentActivityThread").invoke(null);
      Field f = at.getDeclaredField("mActivities");
      f.setAccessible(true);
      Map<?, ?> records = (Map<?, ?>) f.get(thread);
      Activity fallback = null;
      for (Object r : records.values()) {
        Field af = r.getClass().getDeclaredField("activity");
        af.setAccessible(true);
        Activity a = (Activity) af.get(r);
        if (a == null || a.isFinishing()) continue;
        Field pf = r.getClass().getDeclaredField("paused");
        pf.setAccessible(true);
        if (!pf.getBoolean(r)) return a;
        fallback = a;
      }
      return fallback;
    } catch (Throwable t) {
      return sActivity;
    }
  }
}
