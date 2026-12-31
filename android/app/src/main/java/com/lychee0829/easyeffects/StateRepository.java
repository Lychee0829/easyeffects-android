package com.lychee0829.easyeffects;

import android.content.Context;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Iterator;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * Everything the UI needs to talk to the native engine: metadata loading, effect-state
 * defaults, state.json IO through {@code su}, local preset storage, and applying imported
 * upstream presets / APO configs / convolution kernels / RNNoise models.
 *
 * <p>State JSON schema (kept in sync with android/native/src/engine.cpp):</p>
 * {@code {"order":[effectId...],"effects":{id:{"enabled":bool,"bypass":bool,
 * "params":{key:value},"texts":{name:value}}}}}</p>
 */
public final class StateRepository {
    public static final String DIR = "/data/local/tmp/easyeffects";
    public static final String STATE_PATH = DIR + "/state.json";
    public static final String PRESET_DIR = DIR + "/presets";
    public static final String IR_DIR = DIR + "/irs";
    public static final String MODEL_DIR = DIR + "/models";
    public static final String APO_DIR = DIR + "/apo";
    public static final String METERS_PATH = DIR + "/meters.json";

    private static JSONObject metadata;
    private static final Map<String, JSONObject> EFFECTS = new LinkedHashMap<String, JSONObject>();

    private StateRepository() {}

    // ------------------------------------------------------------------ metadata

    public static synchronized JSONObject metadata(Context c) throws Exception {
        if (metadata == null) {
            JSONObject root;
            try (InputStream is = c.getApplicationContext().getAssets().open("metadata.json")) {
                ByteArrayOutputStream bos = new ByteArrayOutputStream();
                byte[] buf = new byte[16384];
                int n;
                while ((n = is.read(buf)) >= 0) {
                    bos.write(buf, 0, n);
                }
                root = new JSONObject(new String(bos.toByteArray(), StandardCharsets.UTF_8));
            }
            JSONArray fx = root.optJSONArray("effects");
            if (fx != null) {
                for (int i = 0; i < fx.length(); i++) {
                    JSONObject e = fx.optJSONObject(i);
                    if (e != null) {
                        EFFECTS.put(e.optString("id"), e);
                    }
                }
            }
            metadata = root;
        }
        return metadata;
    }

    public static List<String> effectOrder(JSONObject meta) {
        List<String> out = new ArrayList<String>();
        JSONArray fx = meta.optJSONArray("effects");
        if (fx != null) {
            for (int i = 0; i < fx.length(); i++) {
                JSONObject e = fx.optJSONObject(i);
                if (e != null) {
                    out.add(e.optString("id"));
                }
            }
        }
        return out;
    }

    public static JSONObject effectMeta(JSONObject meta, String id) {
        JSONArray fx = meta.optJSONArray("effects");
        if (fx != null) {
            for (int i = 0; i < fx.length(); i++) {
                JSONObject e = fx.optJSONObject(i);
                if (e != null && id.equals(e.optString("id"))) {
                    return e;
                }
            }
        }
        return null;
    }

    // ------------------------------------------------------------------ defaults

    public static JSONObject defaultParams(JSONObject effMeta) {
        JSONObject params = new JSONObject();
        JSONArray ps = effMeta != null ? effMeta.optJSONArray("params") : null;
        if (ps != null) {
            for (int i = 0; i < ps.length(); i++) {
                JSONObject p = ps.optJSONObject(i);
                if (p == null) {
                    continue;
                }
                String key = p.optString("key");
                try {
                    if (p.has("def")) {
                        params.put(key, p.opt("def"));
                    } else if (!p.optString("enumLabels", "").isEmpty() || p.has("enumLabels")) {
                        params.put(key, 0);
                    } else {
                        params.put(key, 0.0);
                    }
                } catch (JSONException ignored) {
                }
            }
        }
        return params;
    }

    public static JSONObject defaultTexts(JSONObject effMeta) {
        JSONObject texts = new JSONObject();
        JSONArray ts = effMeta != null ? effMeta.optJSONArray("textParams") : null;
        if (ts != null) {
            for (int i = 0; i < ts.length(); i++) {
                Object t = ts.opt(i);
                String name = t instanceof JSONObject ? ((JSONObject) t).optString("name") : String.valueOf(t);
                String def = t instanceof JSONObject ? ((JSONObject) t).optString("def", "") : "";
                try {
                    texts.put(name, def);
                } catch (JSONException ignored) {
                }
            }
        }
        return texts;
    }

    public static JSONObject defaultEffectState(JSONObject effMeta, boolean enabled) {
        JSONObject e = new JSONObject();
        try {
            e.put("enabled", enabled);
            e.put("bypass", false);
            e.put("params", defaultParams(effMeta));
            e.put("texts", defaultTexts(effMeta));
        } catch (JSONException ignored) {
        }
        return e;
    }

    public static JSONObject defaultState(JSONObject meta) {
        JSONObject root = new JSONObject();
        JSONArray order = new JSONArray();
        JSONObject effects = new JSONObject();
        try {
            for (String id : effectOrder(meta)) {
                order.put(id);
                JSONObject m = effectMeta(meta, id);
                effects.put(id, defaultEffectState(m, false));
            }
            root.put("order", order);
            root.put("effects", effects);
        } catch (JSONException ignored) {
        }
        return root;
    }

    /** Adds missing effects / parameters to a state so older state files stay usable. */
    public static void normalizeState(JSONObject state, JSONObject meta) throws JSONException {
        JSONArray order = state.optJSONArray("order");
        if (order == null) {
            order = new JSONArray();
            state.put("order", order);
        }
        JSONObject effects = state.optJSONObject("effects");
        if (effects == null) {
            effects = new JSONObject();
            state.put("effects", effects);
        }
        List<String> seen = new ArrayList<String>();
        JSONArray fixedOrder = new JSONArray();
        for (int i = 0; i < order.length(); i++) {
            String id = order.optString(i);
            if (!seen.contains(id) && effectMeta(meta, id) != null) {
                seen.add(id);
                fixedOrder.put(id);
            }
        }
        for (String id : effectOrder(meta)) {
            if (!seen.contains(id)) {
                seen.add(id);
                fixedOrder.put(id);
            }
        }
        state.put("order", fixedOrder);

        for (String id : effectOrder(meta)) {
            JSONObject m = effectMeta(meta, id);
            JSONObject e = effects.optJSONObject(id);
            if (e == null) {
                effects.put(id, defaultEffectState(m, false));
                continue;
            }
            if (!e.has("enabled")) {
                e.put("enabled", false);
            }
            if (!e.has("bypass")) {
                e.put("bypass", false);
            }
            JSONObject params = e.optJSONObject("params");
            if (params == null) {
                params = new JSONObject();
                e.put("params", params);
            }
            JSONObject defs = defaultParams(m);
            Iterator<String> it = defs.keys();
            while (it.hasNext()) {
                String k = it.next();
                if (!params.has(k)) {
                    params.put(k, defs.get(k));
                }
            }
            JSONObject texts = e.optJSONObject("texts");
            if (texts == null) {
                texts = new JSONObject();
                e.put("texts", texts);
            }
            JSONObject tdefs = defaultTexts(m);
            Iterator<String> ti = tdefs.keys();
            while (ti.hasNext()) {
                String k = ti.next();
                if (!texts.has(k)) {
                    texts.put(k, tdefs.get(k));
                }
            }
        }
    }

    // ------------------------------------------------------------------ state IO

    public static JSONObject loadState(Context c) throws Exception {
        JSONObject meta = metadata(c);
        String text = null;
        try {
            text = readTextDirect(STATE_PATH);
        } catch (IOException ignored) {
        }
        if (text == null || text.trim().isEmpty()) {
            try {
                text = runSu("cat '" + STATE_PATH + "' 2>/dev/null", null);
            } catch (Exception ignored) {
            }
        }
        JSONObject state;
        if (text == null || text.trim().isEmpty()) {
            state = defaultState(meta);
        } else {
            state = new JSONObject(text);
            normalizeState(state, meta);
            if (state.length() == 0) {
                state = defaultState(meta);
            }
        }
        return state;
    }

    public static void saveState(JSONObject state) throws Exception {
        suWrite(STATE_PATH, state.toString(2));
    }

    public static JSONObject parseState(String text, JSONObject meta) throws Exception {
        JSONObject state = new JSONObject(text);
        if (!state.has("order") || !state.has("effects")) {
            throw new JSONException("Not an EasyEffects state file");
        }
        normalizeState(state, meta);
        return state;
    }

    // ------------------------------------------------------------------ presets

    public static String presetDir() {
        return PRESET_DIR;
    }

    public static boolean isUpstreamPreset(JSONObject json) {
        return json != null && json.opt("output") instanceof JSONObject;
    }

    /**
     * Applies an upstream EasyEffects preset to the current state. The returned state has the
     * preset's enabled effects (in preset order) at the front and every other effect disabled;
     * previously configured parameters of other effects are preserved.
     */
    public static JSONObject applyUpstreamPreset(JSONObject meta, JSONObject current,
                                                 PresetImporter.Result result) throws Exception {
        JSONObject state = new JSONObject();
        JSONArray newOrder = new JSONArray();
        JSONObject newEffects = new JSONObject();
        List<String> inPreset = new ArrayList<String>();
        for (int i = 0; i < result.order.length(); i++) {
            String id = result.order.optString(i);
            if (effectMeta(meta, id) == null) {
                continue;
            }
            inPreset.add(id);
            newOrder.put(id);
            JSONObject e = result.effects.optJSONObject(id);
            if (e == null) {
                e = defaultEffectState(effectMeta(meta, id), false);
            }
            newEffects.put(id, e);
        }
        JSONObject curEffects = current.optJSONObject("effects");
        JSONArray curOrder = current.optJSONArray("order");
        List<String> rest = new ArrayList<String>();
        if (curOrder != null) {
            for (int i = 0; i < curOrder.length(); i++) {
                String id = curOrder.optString(i);
                if (effectMeta(meta, id) != null && !rest.contains(id)) {
                    rest.add(id);
                }
            }
        }
        for (String id : effectOrder(meta)) {
            if (!rest.contains(id)) {
                rest.add(id);
            }
        }
        for (String id : rest) {
            if (inPreset.contains(id)) {
                continue;
            }
            newOrder.put(id);
            JSONObject e = curEffects != null ? curEffects.optJSONObject(id) : null;
            if (e == null) {
                e = defaultEffectState(effectMeta(meta, id), false);
            } else {
                e = new JSONObject(e.toString());
                e.put("enabled", false);
                e.put("bypass", false);
            }
            newEffects.put(id, e);
        }
        state.put("order", newOrder);
        state.put("effects", newEffects);
        normalizeState(state, meta);
        return state;
    }

    /** Applies an APO / GraphicEQ import to the equalizer entry of the given state. */
    public static JSONObject applyApoImport(JSONObject meta, JSONObject current,
                                            ApoImporter.Result result) throws Exception {
        JSONObject state = new JSONObject(current.toString());
        applyApoInto(state, meta, result);
        return state;
    }

    /** Mutating variant used by the UI: applies an APO import to an existing state object. */
    public static void applyApoInto(JSONObject state, JSONObject meta,
                                    ApoImporter.Result result) throws Exception {
        if (result == null || !result.success) {
            throw new IllegalArgumentException("APO configuration could not be parsed");
        }
        ensureEffectOrder(state, meta, "equalizer");
        JSONObject effects = state.optJSONObject("effects");
        if (effects == null) {
            effects = new JSONObject();
            state.put("effects", effects);
        }
        JSONObject metaEq = effectMeta(meta, "equalizer");
        JSONObject e = effects.optJSONObject("equalizer");
        if (e == null) {
            e = defaultEffectState(metaEq, true);
        }
        // Start from default equalizer parameters so stale bands/widths from a previous
        // configuration cannot leak into the newly imported one.
        JSONObject defaults = defaultEffectState(metaEq, true);
        JSONObject params = defaults.optJSONObject("params");
        if (params == null) {
            params = new JSONObject();
        }
        Map<String, Object> mapped = result.toParamMap();
        for (Map.Entry<String, Object> en : mapped.entrySet()) {
            params.put(en.getKey(), en.getValue());
        }
        // Fold the APO preamp into the equalizer's input gain (clamped to its -36..36 dB range).
        double preamp = result.preamp;
        if (Math.abs(preamp) > 1e-9) {
            double gain = params.optDouble("inputGain", 0.0) + preamp;
            gain = Math.max(-36.0, Math.min(36.0, gain));
            params.put("inputGain", gain);
        }
        e.put("params", params);
        e.put("enabled", true);
        e.put("bypass", false);
        effects.put("equalizer", e);
        normalizeState(state, meta);
    }

    /** Sets a convolver kernel path and enables the convolver. */
    public static JSONObject applyKernelImport(JSONObject meta, JSONObject current, String fullPath) throws Exception {
        JSONObject state = new JSONObject(current.toString());
        applyKernelInto(state, meta, fullPath);
        return state;
    }

    public static void applyKernelInto(JSONObject state, JSONObject meta, String fullPath) throws Exception {
        ensureEffectOrder(state, meta, "convolver");
        JSONObject effects = state.optJSONObject("effects");
        JSONObject e = effects.optJSONObject("convolver");
        if (e == null) {
            e = defaultEffectState(effectMeta(meta, "convolver"), true);
        }
        JSONObject texts = e.optJSONObject("texts");
        if (texts == null) {
            texts = new JSONObject();
            e.put("texts", texts);
        }
        texts.put("kernelName", fullPath);
        e.put("texts", texts);
        e.put("enabled", true);
        e.put("bypass", false);
        effects.put("convolver", e);
        normalizeState(state, meta);
    }

    /** Sets an RNNoise model path (and disables useStandardModel) and enables noise_reduction. */
    public static JSONObject applyModelImport(JSONObject meta, JSONObject current, String fullPath) throws Exception {
        JSONObject state = new JSONObject(current.toString());
        applyModelInto(state, meta, fullPath);
        return state;
    }

    public static void applyModelInto(JSONObject state, JSONObject meta, String fullPath) throws Exception {
        ensureEffectOrder(state, meta, "noise_reduction");
        JSONObject effects = state.optJSONObject("effects");
        JSONObject e = effects.optJSONObject("noise_reduction");
        if (e == null) {
            e = defaultEffectState(effectMeta(meta, "noise_reduction"), true);
        }
        JSONObject params = e.optJSONObject("params");
        if (params == null) {
            params = new JSONObject();
            e.put("params", params);
        }
        params.put("useStandardModel", false);
        e.put("params", params);
        JSONObject texts = e.optJSONObject("texts");
        if (texts == null) {
            texts = new JSONObject();
            e.put("texts", texts);
        }
        texts.put("modelName", fullPath);
        e.put("texts", texts);
        e.put("enabled", true);
        e.put("bypass", false);
        effects.put("noise_reduction", e);
        normalizeState(state, meta);
    }

    private static void ensureEffectOrder(JSONObject state, JSONObject meta, String id) throws JSONException {
        JSONArray order = state.optJSONArray("order");
        if (order == null) {
            order = new JSONArray();
            state.put("order", order);
        }
        for (int i = 0; i < order.length(); i++) {
            if (id.equals(order.optString(i))) {
                return;
            }
        }
        JSONArray next = new JSONArray();
        next.put(id);
        for (int i = 0; i < order.length(); i++) {
            next.put(order.optString(i));
        }
        state.put("order", next);
    }

    /**
     * Parses a local preset file (either our native state JSON or an upstream EasyEffects
     * preset) and returns the state to apply. For upstream presets the raw file is stored in
     * the local preset directory by the caller when needed.
     */
    public static JSONObject parsePresetFile(String text, JSONObject meta, JSONObject current,
                                             List<String> warnings) throws Exception {
        JSONObject json = new JSONObject(text);
        if (isUpstreamPreset(json)) {
            PresetImporter.Result r = PresetImporter.importUpstream(json, meta);
            if (warnings != null && r.warnings != null) {
                warnings.addAll(r.warnings);
            }
            return applyUpstreamPreset(meta, current, r);
        }
        return parseState(text, meta);
    }

    /** Stores the raw text of an imported upstream preset as a local preset file. */
    public static String storeUpstreamPreset(String displayName, String rawJson) throws Exception {
        String name = sanitizeName(displayName == null || displayName.isEmpty() ? "preset" : displayName);
        if (!name.toLowerCase().endsWith(".json")) {
            name = name + ".json";
        }
        String path = PRESET_DIR + "/" + name;
        suWrite(path, rawJson);
        return path;
    }

    public static void savePreset(String displayName, String json) throws Exception {
        storeUpstreamPreset(displayName, json);
    }

    public static void deletePreset(String fileName) throws Exception {
        String safe = sanitizeName(fileName);
        runSu("rm -f '" + PRESET_DIR + "/" + safe + "'", null);
    }

    public static List<String> listPresets() {
        List<String> out = new ArrayList<String>();
        try {
            String text = runSu("ls -1 '" + PRESET_DIR + "' 2>/dev/null", null);
            if (text != null) {
                for (String line : text.split("\n")) {
                    String s = line.trim();
                    if (!s.isEmpty() && (s.endsWith(".json"))) {
                        out.add(s);
                    }
                }
            }
        } catch (Exception ignored) {
        }
        return out;
    }

    public static String readPreset(String fileName) throws Exception {
        String safe = sanitizeName(fileName);
        return runSu("cat '" + PRESET_DIR + "/" + safe + "' 2>/dev/null", null);
    }

    // ------------------------------------------------------------------ file imports

    public static String sanitizeName(String name) {
        if (name == null) {
            return "file";
        }
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < name.length(); i++) {
            char ch = name.charAt(i);
            if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')
                    || ch == '.' || ch == '_' || ch == '-') {
                sb.append(ch);
            } else {
                sb.append('_');
            }
        }
        String s = sb.toString();
        while (s.startsWith(".")) {
            s = s.substring(1);
        }
        return s.isEmpty() ? "file" : s;
    }

    /** Writes imported bytes (kernel / model) into the given app directory and returns the full path. */
    public static String importBytes(String dir, String displayName, byte[] data) throws Exception {
        String name = sanitizeName(displayName == null ? "imported" : displayName);
        String path = dir + "/" + name;
        suWriteBytes(path, data);
        return path;
    }

    public static String importKernel(String displayName, byte[] data) throws Exception {
        return importBytes(IR_DIR, displayName, data);
    }

    public static String importModel(String displayName, byte[] data) throws Exception {
        return importBytes(MODEL_DIR, displayName, data);
    }

    /** Saves an APO configuration text so that {@code Include:} directives can resolve it later. */
    public static String storeApoFile(String displayName, String content) throws Exception {
        String name = sanitizeName(displayName == null ? "config.txt" : displayName);
        String path = APO_DIR + "/" + name;
        suWrite(path, content);
        return path;
    }

    /** Reads a previously imported APO include file; returns null when missing. */
    public static String readApoFile(String name) {
        String safe = sanitizeName(name);
        try {
            String text = readTextDirect(APO_DIR + "/" + safe);
            if (text != null && !text.isEmpty()) {
                return text;
            }
        } catch (IOException ignored) {
        }
        try {
            String text = runSu("cat '" + APO_DIR + "/" + safe + "' 2>/dev/null", null);
            if (text != null && !text.trim().isEmpty()) {
                return text;
            }
        } catch (Exception ignored) {
        }
        return null;
    }

    /** Resolver used for APO {@code Include:} directives. */
    public static ApoImporter.IncludeResolver apoIncludeResolver() {
        return new ApoImporter.IncludeResolver() {
            @Override
            public String resolve(String name) {
                return readApoFile(name);
            }
        };
    }

    // ------------------------------------------------------------------ meters

    public static String readMeters() {
        try {
            String text = readTextDirect(METERS_PATH);
            if (text != null && !text.trim().isEmpty()) {
                return text;
            }
        } catch (IOException ignored) {
        }
        try {
            String text = runSu("cat '" + METERS_PATH + "' 2>/dev/null", null);
            if (text != null && !text.trim().isEmpty()) {
                return text;
            }
        } catch (Exception ignored) {
        }
        return null;
    }

    // ------------------------------------------------------------------ low-level IO

    public static String readTextDirect(String path) throws IOException {
        try (InputStream in = new java.io.FileInputStream(path)) {
            ByteArrayOutputStream bos = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            int n;
            while ((n = in.read(buf)) >= 0) {
                bos.write(buf, 0, n);
            }
            return new String(bos.toByteArray(), StandardCharsets.UTF_8);
        }
    }

    public static String runSu(String command, byte[] stdin) throws Exception {
        Process p = new ProcessBuilder("su", "-c", command).redirectErrorStream(true).start();
        try {
            OutputStream os = p.getOutputStream();
            if (stdin != null) {
                os.write(stdin);
            }
            os.close();
        } catch (IOException ignored) {
        }
        String out;
        try (InputStream in = p.getInputStream()) {
            ByteArrayOutputStream bos = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            int n;
            while ((n = in.read(buf)) >= 0) {
                bos.write(buf, 0, n);
            }
            out = new String(bos.toByteArray(), StandardCharsets.UTF_8);
        }
        int rc = p.waitFor();
        if (rc != 0) {
            String msg = out == null ? "" : out.trim();
            throw new IOException("su exited with " + rc + (msg.isEmpty() ? "" : ": " + msg));
        }
        return out == null ? "" : out;
    }

    public static void suWrite(String path, String content) throws Exception {
        suWriteBytes(path, content.getBytes(StandardCharsets.UTF_8));
    }

    public static void suWriteBytes(String path, byte[] content) throws Exception {
        int slash = path.lastIndexOf('/');
        String dir = slash > 0 ? path.substring(0, slash) : ".";
        String tmp = path + ".tmp";
        String cmd = "mkdir -p '" + dir + "' && chmod 755 '" + dir + "'"
                + " && cat > '" + tmp + "' && chmod 644 '" + tmp + "'"
                + " && mv -f '" + tmp + "' '" + path + "'";
        runSu(cmd, content);
    }
}
