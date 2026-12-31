package com.lychee0829.easyeffects;

import java.util.ArrayList;
import java.util.Iterator;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * Imports upstream EasyEffects (Linux) JSON presets into the Android engine state format.
 *
 * <p>Only the upstream "output" section is considered. Its {@code plugins_order} array gives the
 * effect order; instance keys are {@code <upstream-id>#<n>}. Upstream ids that differ from ours
 * (pitch, speex, deepfilternet, rnnoise) are translated. When several instances of the same
 * effect appear, the first one is kept and a warning is recorded. Effects that this port does not
 * implement (e.g. midside_equalizer, multiband_limiter, preamp, output_level, spectrum) are
 * skipped with a warning.
 *
 * <p>The returned effect entries are complete: {@code params} contains every metadata parameter
 * with its default before imported values are overlaid, and {@code texts} contains every text
 * parameter (kernelName/modelName/...). This lets the engine apply the entry without retaining
 * values from the previous state.
 */
public final class PresetImporter {

    private PresetImporter() {}

    /** Result of one import. */
    public static final class Result {
        /** Effect ids in the imported order (only effects that exist in metadata). */
        public final JSONArray order = new JSONArray();
        /** id -> {enabled,bypass,params,texts}. */
        public final JSONObject effects = new JSONObject();
        /** Non-fatal issues, English diagnostic strings. */
        public final List<String> warnings = new ArrayList<>();
        /** False when the preset had no "output" object. */
        public boolean hasOutput;

        public boolean isEmpty() {
            return order.length() == 0;
        }
    }

    private static final class PMeta {
        String key;
        String kind;
        double min;
        double max;
        double def;
        List<String> enumLabels;
    }

    private static final class EMeta {
        String id;
        final Map<String, PMeta> params = new LinkedHashMap<>();
        final Set<String> texts = new LinkedHashSet<>();

        JSONObject defaultParams() {
            JSONObject out = new JSONObject();
            for (PMeta p : params.values()) {
                Object v;
                if ("bool".equals(p.kind)) {
                    v = Boolean.valueOf(p.def != 0.0);
                } else if ("int".equals(p.kind) || "enum".equals(p.kind)) {
                    v = Integer.valueOf((int) Math.round(p.def));
                } else {
                    v = Double.valueOf(p.def);
                }
                try {
                    out.put(p.key, v);
                } catch (JSONException ignored) {
                }
            }
            return out;
        }

        JSONObject defaultTexts() {
            JSONObject out = new JSONObject();
            for (String t : texts) {
                try {
                    out.put(t, "");
                } catch (JSONException ignored) {
                }
            }
            return out;
        }
    }

    private static Map<String, EMeta> parseMeta(JSONObject metadata) {
        Map<String, EMeta> meta = new LinkedHashMap<>();
        JSONArray arr = metadata.optJSONArray("effects");
        if (arr == null) {
            return meta;
        }
        for (int i = 0; i < arr.length(); i++) {
            JSONObject e = arr.optJSONObject(i);
            if (e == null) {
                continue;
            }
            EMeta em = new EMeta();
            em.id = e.optString("id", "");
            JSONArray ps = e.optJSONArray("params");
            if (ps != null) {
                for (int j = 0; j < ps.length(); j++) {
                    JSONObject p = ps.optJSONObject(j);
                    if (p == null) {
                        continue;
                    }
                    PMeta pm = new PMeta();
                    pm.key = p.optString("key", "");
                    pm.kind = p.optString("kind", "float");
                    pm.min = p.optDouble("min", Double.NEGATIVE_INFINITY);
                    pm.max = p.optDouble("max", Double.POSITIVE_INFINITY);
                    pm.def = p.optDouble("def", 0.0);
                    JSONArray labels = p.optJSONArray("enumLabels");
                    if (labels != null) {
                        pm.enumLabels = new ArrayList<>();
                        for (int k = 0; k < labels.length(); k++) {
                            pm.enumLabels.add(labels.optString(k, ""));
                        }
                    }
                    em.params.put(pm.key, pm);
                }
            }
            JSONArray ts = e.optJSONArray("textParams");
            if (ts != null) {
                for (int j = 0; j < ts.length(); j++) {
                    String t = ts.optString(j, "");
                    if (!t.isEmpty()) {
                        em.texts.add(t);
                    }
                }
            }
            meta.put(em.id, em);
        }
        return meta;
    }

    /** Upstream effect id -> our effect id. */
    private static String mapId(String base) {
        switch (base) {
            case "pitch":
                return "pitch_shift";
            case "speex":
                return "speech_processor";
            case "deepfilternet":
                return "deep_noise_remover";
            case "rnnoise":
                return "noise_reduction";
            default:
                return base;
        }
    }

    /** kebab-case (and snake_case) to lowerCamelCase. */
    static String camel(String k) {
        StringBuilder sb = new StringBuilder();
        boolean upper = false;
        for (int i = 0; i < k.length(); i++) {
            char c = k.charAt(i);
            if (c == '-' || c == '_') {
                upper = true;
            } else if (upper) {
                sb.append(Character.toUpperCase(c));
                upper = false;
            } else {
                sb.append(c);
            }
        }
        return sb.toString();
    }

    private static String cap(String s) {
        if (s == null || s.isEmpty()) {
            return "";
        }
        return Character.toUpperCase(s.charAt(0)) + s.substring(1);
    }

    /** Upstream preset key names that do not camel-case to our metadata keys. */
    static String alias(String id, String camelKey) {
        if ("crystalizer".equals(id) && "fixedQuantum".equals(camelKey)) {
            return "useFixedQuantum";
        }
        if ("stereo_tools".equals(id)) {
            switch (camelKey) {
                case "middleLevel":
                    return "mlev";
                case "middlePanorama":
                    return "mpan";
                case "sideLevel":
                    return "slev";
                case "sideBalance":
                    return "sbal";
                default:
                    break;
            }
        }
        if ("voice_suppressor".equals(id)) {
            switch (camelKey) {
                case "maximumInstantaneousFrequency":
                    return "maxInstFreq";
                case "minimumKurtosis":
                    return "minKurtosis";
                default:
                    break;
            }
        }
        return camelKey;
    }

    private static void warn(List<String> warnings, String msg) {
        if (warnings.size() < 256) {
            warnings.add(msg);
        }
    }

    private static void setParam(EMeta em, JSONObject params, String key, Object raw, String ctx,
            List<String> warnings) {
        PMeta pm = em.params.get(key);
        if (pm == null) {
            warn(warnings, "Unknown parameter: " + ctx + "." + key);
            return;
        }
        Object converted = convert(pm, raw, ctx + "." + key, warnings);
        if (converted == null) {
            return;
        }
        try {
            params.put(key, converted);
        } catch (JSONException ignored) {
        }
    }

    private static Object convert(PMeta pm, Object raw, String ctx, List<String> warnings) {
        if (raw == null || raw == JSONObject.NULL) {
            return null;
        }
        switch (pm.kind) {
            case "bool": {
                if (raw instanceof Boolean) {
                    return raw;
                }
                if (raw instanceof Number) {
                    return Boolean.valueOf(((Number) raw).doubleValue() != 0.0);
                }
                String s = String.valueOf(raw).trim().toLowerCase(Locale.ROOT);
                if (s.equals("true") || s.equals("on") || s.equals("yes") || s.equals("1")) {
                    return Boolean.TRUE;
                }
                if (s.equals("false") || s.equals("off") || s.equals("no") || s.equals("0")) {
                    return Boolean.FALSE;
                }
                warn(warnings, "Invalid boolean: " + ctx + "=" + raw);
                return null;
            }
            case "enum": {
                if (pm.enumLabels == null || pm.enumLabels.isEmpty()) {
                    return null;
                }
                int idx = -1;
                if (raw instanceof Number) {
                    idx = (int) Math.round(((Number) raw).doubleValue());
                } else if (raw instanceof Boolean) {
                    idx = ((Boolean) raw) ? 1 : 0;
                } else {
                    String s = String.valueOf(raw).trim();
                    for (int i = 0; i < pm.enumLabels.size(); i++) {
                        if (pm.enumLabels.get(i).equals(s)) {
                            idx = i;
                            break;
                        }
                    }
                    if (idx < 0) {
                        for (int i = 0; i < pm.enumLabels.size(); i++) {
                            if (pm.enumLabels.get(i).equalsIgnoreCase(s)) {
                                idx = i;
                                break;
                            }
                        }
                    }
                    if (idx < 0) {
                        try {
                            idx = (int) Math.round(Double.parseDouble(s));
                        } catch (NumberFormatException ignored) {
                        }
                    }
                    if (idx < 0) {
                        warn(warnings, "Unknown enum label: " + ctx + "=" + raw);
                        return null;
                    }
                }
                idx = Math.max(0, Math.min(pm.enumLabels.size() - 1, idx));
                return Integer.valueOf(idx);
            }
            case "int": {
                double v;
                if (raw instanceof Number) {
                    v = ((Number) raw).doubleValue();
                } else if (raw instanceof Boolean) {
                    v = ((Boolean) raw) ? 1 : 0;
                } else {
                    try {
                        v = Double.parseDouble(String.valueOf(raw).trim());
                    } catch (NumberFormatException ex) {
                        warn(warnings, "Invalid number: " + ctx + "=" + raw);
                        return null;
                    }
                }
                return Integer.valueOf((int) Math.round(clamp(v, pm.min, pm.max)));
            }
            default: { // float
                double v;
                if (raw instanceof Number) {
                    v = ((Number) raw).doubleValue();
                } else if (raw instanceof Boolean) {
                    v = ((Boolean) raw) ? 1 : 0;
                } else {
                    try {
                        v = Double.parseDouble(String.valueOf(raw).trim());
                    } catch (NumberFormatException ex) {
                        warn(warnings, "Invalid number: " + ctx + "=" + raw);
                        return null;
                    }
                }
                if (Double.isNaN(v) || Double.isInfinite(v)) {
                    warn(warnings, "Invalid number: " + ctx + "=" + raw);
                    return null;
                }
                return Double.valueOf(clamp(v, pm.min, pm.max));
            }
        }
    }

    private static double clamp(double v, double min, double max) {
        if (v < min) {
            return min;
        }
        if (v > max) {
            return max;
        }
        return v;
    }

    private static int bandIndex(String key, String prefix) {
        if (!key.startsWith(prefix)) {
            return -1;
        }
        try {
            int n = Integer.parseInt(key.substring(prefix.length()));
            return n >= 0 ? n : -1;
        } catch (NumberFormatException ex) {
            return -1;
        }
    }

    /**
     * Imports an upstream EasyEffects preset JSON.
     *
     * @param preset parsed preset root (may contain output/input sections)
     * @param metadata catalog JSON from assets/metadata.json
     */
    public static Result importUpstream(JSONObject preset, JSONObject metadata) {
        Result r = new Result();
        Map<String, EMeta> meta = parseMeta(metadata);
        if (preset == null) {
            warn(r.warnings, "Empty preset");
            return r;
        }
        JSONObject out = preset.optJSONObject("output");
        if (out == null) {
            warn(r.warnings, "Preset has no output section");
            return r;
        }
        r.hasOutput = true;

        // Instance order: plugins_order first, then remaining object keys.
        Set<String> keys = new LinkedHashSet<>();
        JSONArray po = out.optJSONArray("plugins_order");
        if (po != null) {
            for (int i = 0; i < po.length(); i++) {
                String k = po.optString(i, "");
                if (!k.isEmpty() && out.optJSONObject(k) != null) {
                    keys.add(k);
                }
            }
        }
        for (Iterator<String> it = out.keys(); it.hasNext();) {
            String k = it.next();
            if ("plugins_order".equals(k) || "blocklist".equals(k)) {
                continue;
            }
            if (out.optJSONObject(k) != null) {
                keys.add(k);
            }
        }

        Set<String> seen = new LinkedHashSet<>();
        for (String key : keys) {
            JSONObject inst = out.optJSONObject(key);
            if (inst == null) {
                continue;
            }
            int hash = key.indexOf('#');
            String base = hash >= 0 ? key.substring(0, hash) : key;
            String id = mapId(base);
            EMeta em = meta.get(id);
            if (em == null) {
                warn(r.warnings, "Unknown effect: " + key);
                continue;
            }
            if (!seen.add(id)) {
                warn(r.warnings, "Duplicate instance skipped: " + key);
                continue;
            }
            JSONObject params = em.defaultParams();
            JSONObject texts = em.defaultTexts();
            convertInstance(id, em, inst, params, texts, r.warnings);
            JSONObject entry = new JSONObject();
            try {
                entry.put("enabled", !inst.optBoolean("bypass", false));
                entry.put("bypass", false);
                entry.put("params", params);
                entry.put("texts", texts);
                r.effects.put(id, entry);
                r.order.put(id);
            } catch (JSONException ignored) {
            }
        }
        if (r.order.length() == 0) {
            warn(r.warnings, "No effects imported from output");
        }
        return r;
    }

    private static void convertInstance(String id, EMeta em, JSONObject inst, JSONObject params,
            JSONObject texts, List<String> warnings) {
        String ctx = id;

        // Text parameters: kernel / model paths (a path wins over a bare name; deprecated
        // kernel-path/model-path fall back to kernel-name/model-name).
        if ("convolver".equals(id)) {
            String path = inst.optString("kernel-path", "");
            String name = inst.optString("kernel-name", "");
            try {
                if (!path.isEmpty()) {
                    texts.put("kernelName", path);
                } else if (!name.isEmpty()) {
                    texts.put("kernelName", name);
                }
            } catch (JSONException ignored) {
            }
        }
        if ("noise_reduction".equals(id)) {
            String path = inst.optString("model-path", "");
            String name = inst.optString("model-name", "");
            try {
                if (!path.isEmpty()) {
                    texts.put("modelName", path);
                } else if (!name.isEmpty()) {
                    texts.put("modelName", name);
                }
            } catch (JSONException ignored) {
            }
        }

        for (Iterator<String> it = inst.keys(); it.hasNext();) {
            String key = it.next();
            if ("bypass".equals(key) || "plugins_order".equals(key) || "blocklist".equals(key)) {
                continue;
            }
            if (("convolver".equals(id) && ("kernel-name".equals(key) || "kernel-path".equals(key)))
                    || ("noise_reduction".equals(id)
                            && ("model-name".equals(key) || "model-path".equals(key)))) {
                continue;
            }
            Object raw = inst.opt(key);
            if (raw == null || raw == JSONObject.NULL) {
                continue;
            }
            if (raw instanceof JSONObject) {
                JSONObject obj = (JSONObject) raw;
                if ("sofa".equals(key) && "convolver".equals(id)) {
                    for (Iterator<String> si = obj.keys(); si.hasNext();) {
                        String sk = si.next();
                        setParam(em, params, "targetSofa" + cap(camel(sk)), obj.opt(sk), ctx, warnings);
                    }
                } else if ("sidechain".equals(key)
                        && ("compressor".equals(id) || "expander".equals(id) || "gate".equals(id))) {
                    for (Iterator<String> si = obj.keys(); si.hasNext();) {
                        String sk = si.next();
                        String target = "stereo-split-source".equals(sk)
                                ? "stereoSplitSource"
                                : "sidechain" + cap(camel(sk));
                        setParam(em, params, target, obj.opt(sk), ctx, warnings);
                    }
                } else if ("vad".equals(key) && "speech_processor".equals(id)) {
                    for (Iterator<String> si = obj.keys(); si.hasNext();) {
                        String sk = si.next();
                        String target;
                        switch (sk) {
                            case "enable":
                                target = "enableVad";
                                break;
                            case "probability-start":
                                target = "vadProbabilityStart";
                                break;
                            case "probability-continue":
                                target = "vadProbabilityContinue";
                                break;
                            default:
                                warn(warnings, "Unknown parameter: " + ctx + ".vad." + sk);
                                continue;
                        }
                        setParam(em, params, target, obj.opt(sk), ctx, warnings);
                    }
                } else if ("echo_canceller".equals(id)) {
                    convertEchoCanceller(key, obj, em, params, warnings);
                } else if ("equalizer".equals(id) && ("left".equals(key) || "right".equals(key))) {
                    convertEqualizerSide("right".equals(key), obj, em, params, warnings);
                } else if ("crystalizer".equals(id) && bandIndex(key, "band") >= 0) {
                    convertCrystalizerBand(bandIndex(key, "band"), obj, em, params, warnings);
                } else if (("multiband_compressor".equals(id) || "multiband_gate".equals(id))
                        && bandIndex(key, "band") >= 0) {
                    convertMultibandBand(bandIndex(key, "band"), obj, em, params, warnings);
                } else {
                    warn(warnings, "Unknown object parameter: " + ctx + "." + key);
                }
                continue;
            }
            if (raw instanceof JSONArray) {
                warn(warnings, "Unsupported array parameter: " + ctx + "." + key);
                continue;
            }
            // Plain value.
            String target = alias(id, camel(key));
            if (em.params.containsKey(target)) {
                setParam(em, params, target, raw, ctx, warnings);
            } else if (em.texts.contains(target)) {
                try {
                    texts.put(target, String.valueOf(raw));
                } catch (JSONException ignored) {
                }
            } else {
                warn(warnings, "Unknown parameter: " + ctx + "." + key);
            }
        }
    }

    private static void convertEchoCanceller(String key, JSONObject obj, EMeta em,
            JSONObject params, List<String> warnings) {
        for (Iterator<String> si = obj.keys(); si.hasNext();) {
            String sk = si.next();
            String target = null;
            if ("echo-canceller".equals(key)) {
                switch (sk) {
                    case "enable":
                        target = "enableEchoCanceller";
                        break;
                    case "mobile-mode":
                        target = "echoCancellerMobileMode";
                        break;
                    case "enforce-high-pass":
                        target = "echoCancellerEnforceHighPass";
                        break;
                    case "automatic-gain-control":
                        target = "enableAGC";
                        break;
                    default:
                        break;
                }
            } else if ("noise-suppression".equals(key)) {
                switch (sk) {
                    case "enable":
                        target = "enableNoiseSuppression";
                        break;
                    case "level":
                        target = "noiseSuppressionLevel";
                        break;
                    default:
                        break;
                }
            } else if ("high-pass".equals(key)) {
                switch (sk) {
                    case "enable":
                        target = "enableHighPassFilter";
                        break;
                    case "full-band":
                        target = "highPassFilterFullBand";
                        break;
                    default:
                        break;
                }
            }
            if (target == null) {
                warn(warnings, "Unknown parameter: echo_canceller." + key + "." + sk);
            } else {
                setParam(em, params, target, obj.opt(sk), "echo_canceller", warnings);
            }
        }
    }

    private static void convertEqualizerSide(boolean right, JSONObject block, EMeta em,
            JSONObject params, List<String> warnings) {
        for (Iterator<String> it = block.keys(); it.hasNext();) {
            String k = it.next();
            Object v = block.opt(k);
            if ("num-bands".equals(k)) {
                setParam(em, params, "numBands", v, "equalizer", warnings);
                continue;
            }
            int n = bandIndex(k, "band");
            if (n < 0) {
                warn(warnings, "Unknown parameter: equalizer." + (right ? "right." : "left.") + k);
                continue;
            }
            if (!(v instanceof JSONObject)) {
                continue;
            }
            JSONObject band = (JSONObject) v;
            String prefix = (right ? "rightBand" : "band") + n;
            for (Iterator<String> bi = band.keys(); bi.hasNext();) {
                String field = bi.next();
                setParam(em, params, prefix + cap(camel(field)), band.opt(field), "equalizer", warnings);
            }
        }
    }

    private static void convertCrystalizerBand(int n, JSONObject band, EMeta em, JSONObject params,
            List<String> warnings) {
        for (Iterator<String> bi = band.keys(); bi.hasNext();) {
            String field = bi.next();
            String target;
            switch (field) {
                case "intensity":
                    target = "intensityBand" + n;
                    break;
                case "mute":
                    target = "muteBand" + n;
                    break;
                case "bypass":
                    target = "bypassBand" + n;
                    break;
                default:
                    target = "band" + n + cap(camel(field));
                    break;
            }
            setParam(em, params, target, band.opt(field), "crystalizer", warnings);
        }
    }

    private static void convertMultibandBand(int n, JSONObject band, EMeta em, JSONObject params,
            List<String> warnings) {
        for (Iterator<String> bi = band.keys(); bi.hasNext();) {
            String field = bi.next();
            String target;
            if ("enable-band".equals(field)) {
                target = "band" + n + "Enable";
            } else if ("split-frequency".equals(field)) {
                target = "band" + n + "SplitFrequency";
            } else {
                target = "band" + n + cap(camel(field));
            }
            setParam(em, params, target, band.opt(field), "multiband.band" + n, warnings);
        }
    }
}
