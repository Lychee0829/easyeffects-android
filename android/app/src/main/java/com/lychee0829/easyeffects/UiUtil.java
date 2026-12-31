package com.lychee0829.easyeffects;

import android.content.Context;
import java.util.Locale;
import org.json.JSONObject;

/** Small shared UI/number helpers for the JSON-driven controls. */
final class UiUtil {
    private UiUtil() {}

    static int dp(Context c, int value) {
        return Math.round(value * c.getResources().getDisplayMetrics().density);
    }

    /** Rounds a metadata step (which may carry float noise such as 0.009999999776) to a sane value. */
    static double normalizeStep(double step) {
        if (!(step > 0.0) || Double.isNaN(step) || Double.isInfinite(step)) {
            return 0.01;
        }
        double s = Math.round(step * 1e6) / 1e6;
        return s > 0.0 ? s : 0.01;
    }

    static int decimalsFor(double step) {
        double s = normalizeStep(step);
        int d = 0;
        while (d < 6) {
            double scaled = s * Math.pow(10, d);
            if (Math.abs(scaled - Math.rint(scaled)) < 1e-4) {
                break;
            }
            d++;
        }
        return d;
    }

    /** Clamps, rounds (int) or quantizes to the step, and normalizes negative-zero noise. */
    static double quantize(double value, double min, double max, boolean isInt, double step) {
        double v = value;
        if (Double.isNaN(v) || Double.isInfinite(v)) {
            v = min;
        }
        if (v < min) v = min;
        if (v > max) v = max;
        if (isInt) {
            v = Math.round(v);
        } else {
            double s = normalizeStep(step);
            v = min + Math.round((v - min) / s) * s;
        }
        if (v < min) v = min;
        if (v > max) v = max;
        return Math.round(v * 1e9) / 1e9;
    }

    static String formatNumber(double value, boolean isInt, double step) {
        if (isInt) {
            return Long.toString(Math.round(value));
        }
        int decimals = decimalsFor(step);
        return String.format(Locale.US, "%." + decimals + "f", value);
    }

    static float valueToSlider(double value, double min, double max, boolean log) {
        if (!(max > min)) {
            return 0f;
        }
        double t;
        if (log && min > 0.0 && max > 0.0) {
            t = Math.log(value / min) / Math.log(max / min);
        } else {
            t = (value - min) / (max - min);
        }
        if (Double.isNaN(t) || Double.isInfinite(t)) {
            t = 0.0;
        }
        t = Math.max(0.0, Math.min(1.0, t));
        return (float) Math.round(t * 100.0);
    }

    static double sliderToValue(float sliderValue, double min, double max, boolean log) {
        double t = Math.max(0.0, Math.min(1.0, sliderValue / 100.0));
        if (!(max > min)) {
            return min;
        }
        if (log && min > 0.0 && max > 0.0) {
            return min * Math.pow(max / min, t);
        }
        return min + (max - min) * t;
    }

    static boolean readBool(Object value, boolean def) {
        if (value instanceof Boolean) {
            return ((Boolean) value).booleanValue();
        }
        if (value instanceof Number) {
            return ((Number) value).doubleValue() != 0.0;
        }
        if (value instanceof String) {
            String s = ((String) value).trim();
            return "true".equalsIgnoreCase(s) || "1".equals(s);
        }
        return def;
    }

    static double readNumber(JSONObject params, String key, double def) {
        Object value = params.opt(key);
        if (value instanceof Number) {
            return ((Number) value).doubleValue();
        }
        if (value instanceof String) {
            try {
                return Double.parseDouble(((String) value).trim());
            } catch (Exception ignored) {
            }
        }
        if (value instanceof Boolean) {
            return ((Boolean) value).booleanValue() ? 1.0 : 0.0;
        }
        return def;
    }

    static int readEnum(JSONObject param, JSONObject params, String key) {
        JSONArrayLike labels = new JSONArrayLike(param.optJSONArray("enumLabels"));
        Object value = params.opt(key);
        if (value instanceof Number) {
            return labels.clamp((int) Math.round(((Number) value).doubleValue()));
        }
        if (value instanceof String) {
            String s = ((String) value).trim();
            try {
                return labels.clamp((int) Math.round(Double.parseDouble(s)));
            } catch (Exception ignored) {
            }
            int idx = labels.indexOf(s);
            if (idx >= 0) {
                return idx;
            }
        }
        return labels.clamp((int) Math.round(param.optDouble("def", 0.0)));
    }

    /** Tiny wrapper that avoids repeating null checks around enumLabels arrays. */
    static final class JSONArrayLike {
        private final org.json.JSONArray a;

        JSONArrayLike(org.json.JSONArray a) {
            this.a = a;
        }

        int length() {
            return a == null ? 0 : a.length();
        }

        String get(int i) {
            return a == null ? "" : a.optString(i, "");
        }

        int indexOf(String s) {
            int n = length();
            for (int i = 0; i < n; i++) {
                if (get(i).equals(s)) {
                    return i;
                }
            }
            for (int i = 0; i < n; i++) {
                if (get(i).equalsIgnoreCase(s)) {
                    return i;
                }
            }
            return -1;
        }

        int clamp(int i) {
            int n = length();
            if (n <= 0) {
                return 0;
            }
            return Math.max(0, Math.min(n - 1, i));
        }
    }
}
