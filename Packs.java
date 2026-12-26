package aurora;

import android.app.Activity;
import android.content.SharedPreferences;
import android.os.Handler;
import android.os.Looper;
import android.webkit.JsPromptResult;
import android.webkit.WebChromeClient;
import android.webkit.WebView;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import org.json.JSONArray;
import org.json.JSONObject;

// Отдельный класс: включает один пак анимаций, выбранный в меню Aurora.
// Вызывается из MainActivity.onCreate до загрузки игры, поэтому игра читает уже готовый список паков.
public class Packs {
    static Activity act;
    static String last = "ещё не применялось";

    public static void start(final Activity a) {
        act = a;
        applyAnim(a);
        final Handler h = new Handler(Looper.getMainLooper());
        h.postDelayed(new Runnable() {
            int tries = 0;
            public void run() {
                try {
                    java.lang.reflect.Field f = Class.forName("aurora.Overlay").getDeclaredField("web");
                    f.setAccessible(true);
                    Object w = f.get(null);
                    if (w != null) { ((WebView) w).setWebChromeClient(new Chrome()); return; }
                } catch (Throwable t) { }
                if (++tries < 90) h.postDelayed(this, 1000);
            }
        }, 3000);
    }

    // Команды из меню приходят через prompt('AURORA:команда', аргумент)
    static class Chrome extends WebChromeClient {
        @Override
        public boolean onJsPrompt(WebView view, String url, String message, String def, JsPromptResult result) {
            if (message != null && message.startsWith("AURORA:")) {
                result.confirm(handle(message.substring(7), def));
                return true;
            }
            return super.onJsPrompt(view, url, message, def, result);
        }
    }

    static String handle(String cmd, String arg) {
        try {
            SharedPreferences sp = act.getSharedPreferences("aurora", 0);
            if (cmd.equals("setAnim")) {
                String n = arg == null ? "" : arg;
                if (!n.matches("[A-Za-z0-9_]*")) return "bad";
                sp.edit().putString("anim", n).apply();
                return "ok";
            }
            if (cmd.equals("getAnim")) return sp.getString("anim", "");
            if (cmd.equals("animStatus")) return last;
        } catch (Throwable t) {
            return "error " + t;
        }
        return "";
    }

    static void applyAnim(Activity a) {
        try {
            SharedPreferences sp = a.getSharedPreferences("aurora", 0);
            String sel = sp.getString("anim", "");
            String old = sp.getString("anim_uuid", "");
            File ext = a.getExternalFilesDir(null);
            if (ext == null) { last = "нет доступа к папке игры"; return; }
            File base = new File(ext, "games/com.mojang");
            File dir = new File(base, "resource_packs/AuroraAnim");
            File gl = new File(base, "minecraftpe/global_resource_packs.json");
            String uuid = "";
            JSONArray ver = new JSONArray("[1,0,0]");
            del(dir);
            if (!sel.isEmpty()) {
                dir.mkdirs();
                ZipInputStream zin = new ZipInputStream(a.getAssets().open("aurora/packs/" + sel + ".mcpack"));
                String root = dir.getCanonicalPath() + File.separator;
                ZipEntry e;
                byte[] buf = new byte[8192];
                while ((e = zin.getNextEntry()) != null) {
                    if (e.isDirectory()) continue;
                    File f = new File(dir, e.getName());
                    if (!f.getCanonicalPath().startsWith(root)) continue;
                    f.getParentFile().mkdirs();
                    FileOutputStream o = new FileOutputStream(f);
                    int n;
                    while ((n = zin.read(buf)) > 0) o.write(buf, 0, n);
                    o.close();
                }
                zin.close();
                JSONObject head = new JSONObject(readAll(new File(dir, "manifest.json"))).getJSONObject("header");
                uuid = head.getString("uuid");
                ver = head.getJSONArray("version");
            }
            JSONArray arr = new JSONArray();
            if (gl.exists()) {
                try { arr = new JSONArray(readAll(gl)); } catch (Throwable t) { arr = new JSONArray(); }
            }
            JSONArray out = new JSONArray();
            for (int i = 0; i < arr.length(); i++) {
                JSONObject o = arr.optJSONObject(i);
                if (o == null) continue;
                String id = o.optString("pack_id");
                if (id.equals(old) || id.equals(uuid)) continue;
                out.put(o);
            }
            if (!sel.isEmpty()) {
                JSONObject o = new JSONObject();
                o.put("pack_id", uuid);
                o.put("version", ver);
                out.put(o);
            }
            gl.getParentFile().mkdirs();
            write(gl, out.toString());
            sp.edit().putString("anim_uuid", uuid).apply();
            last = sel.isEmpty() ? "анимации выключены" : "включён пак " + sel;
        } catch (Throwable t) {
            last = "ошибка: " + t;
        }
    }

    static String readAll(File f) throws IOException {
        FileInputStream in = new FileInputStream(f);
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        byte[] b = new byte[4096];
        int n;
        while ((n = in.read(b)) > 0) o.write(b, 0, n);
        in.close();
        return o.toString("UTF-8");
    }

    static void write(File f, String s) throws IOException {
        FileOutputStream o = new FileOutputStream(f);
        o.write(s.getBytes("UTF-8"));
        o.close();
    }

    static void del(File f) {
        if (f.isDirectory()) {
            File[] l = f.listFiles();
            if (l != null) for (File x : l) del(x);
        }
        f.delete();
    }
}
