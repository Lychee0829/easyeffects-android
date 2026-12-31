package com.lychee0829.easyeffects;

import android.content.Context;
import android.content.SharedPreferences;
import java.io.InputStream;
import java.util.Locale;
import org.json.JSONObject;

/**
 * Tiny translation helper. The app ships {@code assets/i18n_zh.json}, a flat map from the
 * English source strings (effect names, descriptions, parameter labels, enum labels and UI
 * strings) to Simplified Chinese. Language preference values:
 * {@code system} (follow the device), {@code zh} (Simplified Chinese), {@code en} (English).
 */
public final class Tr {
    private static final String PREFS = "ee_prefs";
    private static final String KEY_LANG = "lang";

    private static JSONObject zh;
    private static boolean zhLoaded;
    private static String resolvedLang = "en";
    private static boolean zhFailed;

    private Tr() {}

    private static SharedPreferences prefs(Context c) {
        return c.getApplicationContext().getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    public static String storedLang(Context c) {
        String v = prefs(c).getString(KEY_LANG, "system");
        if (!"system".equals(v) && !"zh".equals(v) && !"en".equals(v)) {
            return "system";
        }
        return v;
    }

    public static void setLang(Context c, String value) {
        synchronized (Tr.class) {
            prefs(c).edit().putString(KEY_LANG, value).apply();
            resolvedLang = resolve(c);
        }
    }

    /** Resolves the language preference to "zh" or "en". */
    public static String resolve(Context c) {
        String v = storedLang(c);
        if (!"system".equals(v)) {
            return v;
        }
        return Locale.getDefault().getLanguage().toLowerCase(Locale.ROOT).startsWith("zh") ? "zh" : "en";
    }

    /** Re-reads the preference; call from Activity onCreate/onResume. */
    public static void sync(Context c) {
        synchronized (Tr.class) {
            resolvedLang = resolve(c);
            if ("zh".equals(resolvedLang) && !zhLoaded && !zhFailed) {
                try (InputStream is = c.getApplicationContext().getAssets().open("i18n_zh.json")) {
                    java.io.ByteArrayOutputStream bos = new java.io.ByteArrayOutputStream();
                    byte[] buf = new byte[8192];
                    int n;
                    while ((n = is.read(buf)) >= 0) {
                        bos.write(buf, 0, n);
                    }
                    zh = new JSONObject(new String(bos.toByteArray(), "UTF-8"));
                    zhLoaded = true;
                } catch (Throwable t) {
                    zhFailed = true;
                    zh = null;
                }
            }
        }
    }

    public static boolean isZh() {
        return "zh".equals(resolvedLang);
    }

    /** Translates an English source string into the current language. */
    public static String t(Context c, String en) {
        if (en == null) {
            return "";
        }
        sync(c);
        if (!"zh".equals(resolvedLang)) {
            return en;
        }
        JSONObject map = zh;
        if (map == null) {
            return en;
        }
        String v = map.optString(en, "");
        return v.isEmpty() ? en : v;
    }

    /** Translates when a context is unavailable (uses the last resolved language). */
    public static String t(String en) {
        if (en == null) {
            return "";
        }
        if (!"zh".equals(resolvedLang)) {
            return en;
        }
        JSONObject map = zh;
        String v = map == null ? "" : map.optString(en, "");
        return v.isEmpty() ? en : v;
    }
}
