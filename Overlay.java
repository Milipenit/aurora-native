package aurora;

import android.app.Activity;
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
    static PassWebView web;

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

        FrameLayout root = new FrameLayout(a);
        root.addView(w, new FrameLayout.LayoutParams(-1, -1));

        int px = (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, 40,
                a.getResources().getDisplayMetrics());
        Button b = new Button(a);
        b.setText("A");
        b.setPadding(0, 0, 0, 0);
        b.setTextColor(Color.parseColor("#5eead4"));
        b.setBackgroundColor(Color.parseColor("#99000000"));
        b.setOnClickListener(new View.OnClickListener() {
            public void onClick(View v) {
                w.evaluateJavascript(
                    "toggle(!document.getElementById('menu').classList.contains('open'))", null);
            }
        });
        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(px, px, Gravity.TOP | Gravity.RIGHT);
        lp.topMargin = px / 4;
        lp.rightMargin = px / 4;
        root.addView(b, lp);

        a.addContentView(root, new ViewGroup.LayoutParams(-1, -1));
    }
}
