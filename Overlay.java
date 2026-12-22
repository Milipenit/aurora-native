package aurora;

import android.app.Activity;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.os.Handler;
import android.os.Looper;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.webkit.JavascriptInterface;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.widget.Button;
import android.widget.FrameLayout;

public class Overlay {
    public static native String status();
    public static native String scan();
    public static native String scanOpts();
    public static native String valFirst(float v);
    public static native String valNext(float v);
    public static native String valResult();
    public static native String valWrite(float v);
    public static native String scanOptsResult();
    public static native void setFx(float gamma, float zoom);
    static PassWebView web;
    static final long[] taps = new long[64];
    static int ti = 0;
    static synchronized void addTap() { taps[ti++ % 64] = System.currentTimeMillis(); }
    static synchronized int cps() {
        long n = System.currentTimeMillis(); int c = 0;
        for (long t : taps) if (n - t < 1000) c++;
        return c;
    }

    // Считает касания в правой половине экрана (атака и ломание), касания идут дальше в игру
    static class TouchRoot extends FrameLayout {
        TouchRoot(Activity a) { super(a); }
        @Override public boolean dispatchTouchEvent(MotionEvent e) {
            int m = e.getActionMasked();
            if (m == MotionEvent.ACTION_DOWN || m == MotionEvent.ACTION_POINTER_DOWN) {
                int i = e.getActionIndex();
                if (e.getX(i) > getWidth() / 2f) addTap();
            }
            return super.dispatchTouchEvent(e);
        }
    }

    // Вызывается из MainActivity.onCreate
    public static void show(final Activity a) {
        try { System.loadLibrary("aurora"); } catch (Throwable t) { }
        new Handler(Looper.getMainLooper()).postDelayed(new Runnable() {
            public void run() { try { build(a); } catch (Throwable t) { } }
        }, 5000);
    }

    // Пока меню закрыто, касания проходят сквозь него в игру
    static class PassWebView extends WebView {
        volatile boolean open = false;
        PassWebView(Activity a) { super(a); }
        @Override public boolean dispatchTouchEvent(MotionEvent e) {
            return open && super.dispatchTouchEvent(e);
        }
    }

    static class Bridge {
        @JavascriptInterface public String status() {
            try { return Overlay.status(); } catch (Throwable t) { return "{\"fps\":0,\"stage\":0}"; }
        }
        @JavascriptInterface public String scan() {
            try { return Overlay.scan(); } catch (Throwable t) { return "Ошибка: " + t; }
        }
        @JavascriptInterface public void setFx(double g, double z) {
            try { Overlay.setFx((float) g, (float) z); } catch (Throwable t) { }
        }
        @JavascriptInterface public String scanOptsResult() {
            try { return Overlay.scanOptsResult(); } catch (Throwable t) { return "Ошибка: " + t; }
        }
        @JavascriptInterface public String valFirst(double v) {
            try { return Overlay.valFirst((float) v); } catch (Throwable t) { return "Ошибка: " + t; }
        }
        @JavascriptInterface public String valNext(double v) {
            try { return Overlay.valNext((float) v); } catch (Throwable t) { return "Ошибка: " + t; }
        }
        @JavascriptInterface public String valResult() {
            try { return Overlay.valResult(); } catch (Throwable t) { return "Ошибка: " + t; }
        }
        @JavascriptInterface public String valWrite(double v) {
            try { return Overlay.valWrite((float) v); } catch (Throwable t) { return "Ошибка: " + t; }
        }
        @JavascriptInterface public String scanOpts() {
            try { return Overlay.scanOpts(); } catch (Throwable t) { return "Ошибка: " + t; }
        }
        @JavascriptInterface public int cps() { return Overlay.cps(); }
        @JavascriptInterface public void setOpen(boolean o) { if (web != null) web.open = o; }
    }

    static void build(Activity a) {
        final PassWebView w = new PassWebView(a);
        web = w;
        w.setBackgroundColor(Color.TRANSPARENT);
        WebSettings s = w.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        w.addJavascriptInterface(new Bridge(), "Aurora");
        w.loadUrl("file:///android_asset/aurora/aurora_menu.html");

        FrameLayout root = new TouchRoot(a);
        root.addView(w, new FrameLayout.LayoutParams(-1, -1));

        final int px = (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, 44,
                a.getResources().getDisplayMetrics());
        final int sw = a.getResources().getDisplayMetrics().widthPixels;
        final int sh = a.getResources().getDisplayMetrics().heightPixels;
        final SharedPreferences sp = a.getSharedPreferences("aurora", 0);
        Button b = new Button(a);
        b.setText("A");
        b.setPadding(0, 0, 0, 0);
        b.setTextColor(Color.parseColor("#5eead4"));
        b.setBackgroundColor(Color.parseColor("#99000000"));
        final FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(px, px, Gravity.TOP | Gravity.LEFT);
        lp.leftMargin = sp.getInt("bx", sw - px - px / 4);
        lp.topMargin = sp.getInt("by", px / 4);
        final int[] st = new int[5];
        b.setOnTouchListener(new View.OnTouchListener() {
            public boolean onTouch(View v, MotionEvent e) {
                switch (e.getActionMasked()) {
                    case MotionEvent.ACTION_DOWN:
                        st[0] = (int) e.getRawX(); st[1] = (int) e.getRawY();
                        st[2] = lp.leftMargin; st[3] = lp.topMargin; st[4] = 0;
                        return true;
                    case MotionEvent.ACTION_MOVE:
                        int dx = (int) e.getRawX() - st[0], dy = (int) e.getRawY() - st[1];
                        if (Math.abs(dx) + Math.abs(dy) > px / 3) st[4] = 1;
                        if (st[4] == 1) {
                            lp.leftMargin = Math.max(0, Math.min(sw - px, st[2] + dx));
                            lp.topMargin = Math.max(0, Math.min(sh - px, st[3] + dy));
                            v.setLayoutParams(lp);
                        }
                        return true;
                    case MotionEvent.ACTION_UP:
                        if (st[4] == 1) {
                            sp.edit().putInt("bx", lp.leftMargin).putInt("by", lp.topMargin).apply();
                        } else {
                            w.evaluateJavascript(
                                "toggle(!document.getElementById('menu').classList.contains('open'))", null);
                        }
                        return true;
                }
                return true;
            }
        });
        root.addView(b, lp);

        a.addContentView(root, new ViewGroup.LayoutParams(-1, -1));
    }
}
