import com.lychee0829.easyeffects.PresetImporter;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * Host-side (JVM, org.json) checks for the upstream EasyEffects preset importer.
 * Build/run (from the repository root):
 * javac -cp .tools/lib/json-20240303.jar -d /tmp/ee_preset_test \
 *   android/app/src/main/java/com/lychee0829/easyeffects/PresetImporter.java \
 *   android/app/tests/PresetImporterTest.java
 * java -cp .tools/lib/json-20240303.jar:/tmp/ee_preset_test PresetImporterTest \
 *   android/app/assets/metadata.json [sample-preset.json]
 */
public final class PresetImporterTest {
    private static int checks;
    private static int failures;

    private static void check(boolean ok, String msg) {
        checks++;
        if (!ok) {
            failures++;
            System.out.println("FAIL: " + msg);
        }
    }

    private static JSONObject effect(JSONObject meta, String id) {
        JSONArray fx = meta.getJSONArray("effects");
        for (int i = 0; i < fx.length(); i++) {
            JSONObject e = fx.getJSONObject(i);
            if (id.equals(e.getString("id"))) {
                return e;
            }
        }
        return null;
    }

    private static boolean hasParam(JSONObject meta, String id, String key) {
        JSONArray ps = effect(meta, id).getJSONArray("params");
        for (int i = 0; i < ps.length(); i++) {
            if (key.equals(ps.getJSONObject(i).getString("key"))) {
                return true;
            }
        }
        return false;
    }

    private static void expectParam(PresetImporter.Result r, JSONObject meta, String id, String key, Object value) {
        JSONObject e = r.effects.optJSONObject(id);
        check(e != null, "effect present: " + id);
        if (e == null) {
            return;
        }
        check(hasParam(meta, id, key), "metadata has param " + id + "." + key);
        check(e.getJSONObject("params").has(key), "params has " + id + "." + key);
        if (value != null && e.getJSONObject("params").has(key)) {
            Object got = e.getJSONObject("params").get(key);
            check(String.valueOf(got).equals(String.valueOf(value)),
                    id + "." + key + " = " + value + " (got " + got + ")");
        }
    }

    public static void main(String[] args) throws Exception {
        if (args.length < 1) {
            System.out.println("usage: PresetImporterTest <metadata.json> [sample preset]");
            System.exit(2);
        }
        JSONObject meta = new JSONObject(new String(Files.readAllBytes(Paths.get(args[0])), StandardCharsets.UTF_8));

        // ---- synthetic upstream preset exercising the nested/aliased fields ----
        String syn = "{\n"
                + "  \"output\": {\n"
                + "    \"gate#0\": {\"bypass\": false, \"attack\": 10.0, \"release\": 100.0, \"threshold\": -30.0, \"ratio\": 2.0, \"input-to-sidechain\": -70.0, \"sidechain\": {\"type\": \"Internal\", \"mode\": \"RMS\", \"source\": \"Middle\", \"stereo-split-source\": \"Left\", \"preamp\": 0.0, \"reactivity\": 10.0, \"lookahead\": 0.0}, \"hpf-mode\": \"Off\", \"hpf-frequency\": 90.0},\n"
                + "    \"compressor#0\": {\"bypass\": false, \"mode\": \"Downward\", \"attack\": 20.0, \"release\": 150.0, \"threshold\": -18.0, \"ratio\": 4.0, \"knee\": 0.0, \"makeup\": 0.0, \"sidechain\": {\"type\": \"External\", \"mode\": \"Peak\", \"source\": \"Rear\", \"stereo-split-source\": \"Mid/Side\", \"preamp\": 0.0, \"reactivity\": 10.0, \"lookahead\": 0.0}, \"stereo-split\": false, \"input-to-sidechain\": -60.0, \"sidechain-to-input\": -80.01, \"input-to-link\": -80.01, \"link-to-input\": -80.01, \"sidechain-to-link\": -80.01, \"link-to-sidechain\": -80.01},\n"
                + "    \"crystalizer#0\": {\"bypass\": false, \"adaptive-intensity\": false, \"fixed-quantum\": true, \"transition-band\": 1000.0, \"oversampling\": 2, \"oversampling-quality\": 0, \"band0\": {\"intensity\": 1.5, \"mute\": true, \"bypass\": true}, \"band1\": {\"intensity\": -2.0, \"mute\": false, \"bypass\": false}},\n"
                + "    \"equalizer#0\": {\"bypass\": false, \"split-channels\": true, \"pitch-left\": 0.0, \"pitch-right\": 0.0, \"num-bands\": 2, \"mode\": \"IIR\", \"left\": {\"band0\": {\"type\": \"Bell\", \"mode\": \"APO (DR)\", \"slope\": \"x1\", \"solo\": false, \"mute\": false, \"gain\": 5.0, \"frequency\": 100.0, \"q\": 2.0, \"width\": 1.25}, \"band1\": {\"type\": \"Hi-shelf\", \"mode\": \"RLC (BT)\", \"slope\": \"x2\", \"solo\": true, \"mute\": false, \"gain\": -3.0, \"frequency\": 8000.0, \"q\": 0.7, \"width\": 0.5}}, \"right\": {\"band0\": {\"type\": \"Bell\", \"mode\": \"APO (DR)\", \"slope\": \"x1\", \"solo\": false, \"mute\": false, \"gain\": 2.0, \"frequency\": 200.0, \"q\": 1.5, \"width\": 0.5}}},\n"
                + "    \"multiband_compressor#0\": {\"bypass\": false, \"compressor-mode\": \"Modern\", \"envelope-boost\": \"Pink BT\", \"slope\": \"24 dB/oct\", \"stereo-split\": false, \"input-to-sidechain\": -80.01, \"band0\": {\"compressor-enable\": true, \"mute\": false, \"solo\": false, \"attack-threshold\": -20.0, \"attack-time\": 20.0, \"release-threshold\": -20.0, \"release-time\": 200.0, \"hold-time\": 0.0, \"ratio\": 3.0, \"knee\": 0.0, \"makeup\": 0.0, \"compression-mode\": \"Upward\", \"sidechain-type\": \"Internal\", \"sidechain-mode\": \"RMS\", \"sidechain-source\": \"Middle\", \"sidechain-preamp\": 0.0, \"sidechain-reactivity\": 10.0, \"sidechain-lookahead\": 0.0}, \"band1\": {\"enable-band\": true, \"split-frequency\": 200.0}},\n"
                + "    \"convolver#0\": {\"bypass\": false, \"kernel-name\": \"room.irs\", \"ir-width\": 100, \"autogain\": true, \"dry\": -100.0, \"wet\": 0.0, \"sofa\": {\"azimuth\": 30.0, \"elevation\": 10.0, \"radius\": 2.0}},\n"
                + "    \"rnnoise#0\": {\"bypass\": false, \"model-name\": \"mine.rnnn\", \"enable-vad\": true, \"vad-thres\": 60.0, \"use-standard-model\": false},\n"
                + "    \"speex#0\": {\"bypass\": false, \"enable-denoise\": true, \"noise-suppression\": 10, \"enable-agc\": false, \"vad\": {\"enable\": true, \"probability-start\": 50, \"probability-continue\": 80}, \"enable-dereverb\": false},\n"
                + "    \"echo_canceller#0\": {\"bypass\": false, \"echo-canceller\": {\"enable\": true, \"mobile-mode\": false, \"enforce-high-pass\": true, \"automatic-gain-control\": true}, \"noise-suppression\": {\"enable\": true, \"level\": \"High\"}, \"high-pass\": {\"enable\": true, \"full-band\": false}},\n"
                + "    \"stereo_tools#0\": {\"bypass\": false, \"middle-level\": -2.0, \"middle-panorama\": 0.5, \"side-level\": 1.0, \"side-balance\": -0.25},\n"
                + "    \"unknown#0\": {\"bypass\": false},\n"
                + "    \"gate#1\": {\"bypass\": false},\n"
                + "    \"plugins_order\": [\"gate#0\", \"compressor#0\", \"crystalizer#0\", \"equalizer#0\", \"multiband_compressor#0\", \"convolver#0\", \"rnnoise#0\", \"speex#0\", \"echo_canceller#0\", \"stereo_tools#0\", \"unknown#0\", \"gate#1\"]\n"
                + "  }\n"
                + "}";
        JSONObject sample = new JSONObject(syn);
        PresetImporter.Result r = PresetImporter.importUpstream(sample, meta);
        check(r.hasOutput, "synthetic preset has output");
        check(r.order.length() == 10, "order length 10 (unknown/dup skipped), got " + r.order.length());
        check(r.order.optString(0).equals("gate"), "order[0] gate");
        check(r.order.optString(7).equals("speech_processor"), "speex mapped to speech_processor");
        check(r.order.optString(6).equals("noise_reduction"), "rnnoise mapped to noise_reduction");
        boolean warnedUnknown = false;
        boolean warnedDup = false;
        for (String w : r.warnings) {
            if (w.contains("unknown")) {
                warnedUnknown = true;
            }
            if (w.contains("gate#1")) {
                warnedDup = true;
            }
        }
        check(warnedUnknown, "warns unknown effect");
        check(warnedDup, "warns duplicate instance");
        expectParam(r, meta, "gate", "sidechainType", 0);
        expectParam(r, meta, "gate", "sidechainMode", 1);
        expectParam(r, meta, "gate", "sidechainSource", 0);
        expectParam(r, meta, "gate", "inputToSidechain", -70.0);
        expectParam(r, meta, "gate", "hpfFrequency", 90.0);
        expectParam(r, meta, "compressor", "mode", 0);
        expectParam(r, meta, "compressor", "sidechainType", 2);
        expectParam(r, meta, "compressor", "stereoSplitSource", 2);
        expectParam(r, meta, "compressor", "inputToSidechain", -60.0);
        expectParam(r, meta, "crystalizer", "useFixedQuantum", true);
        expectParam(r, meta, "crystalizer", "intensityBand0", 1.5);
        expectParam(r, meta, "crystalizer", "muteBand0", true);
        expectParam(r, meta, "crystalizer", "bypassBand1", false);
        expectParam(r, meta, "crystalizer", "intensityBand1", -2.0);
        expectParam(r, meta, "equalizer", "splitChannels", true);
        expectParam(r, meta, "equalizer", "numBands", 2);
        expectParam(r, meta, "equalizer", "band0Gain", 5.0);
        expectParam(r, meta, "equalizer", "band0Type", 1); // Bell
        expectParam(r, meta, "equalizer", "band0Mode", 6); // APO (DR)
        expectParam(r, meta, "equalizer", "band0Width", 1.25);
        expectParam(r, meta, "equalizer", "band1Solo", true);
        expectParam(r, meta, "equalizer", "band1Type", 3); // Hi-shelf
        expectParam(r, meta, "equalizer", "band1Slope", 1); // x2
        expectParam(r, meta, "equalizer", "rightBand0Gain", 2.0);
        expectParam(r, meta, "equalizer", "rightBand0Frequency", 200.0);
        expectParam(r, meta, "multiband_compressor", "compressorMode", 1); // Modern
        expectParam(r, meta, "multiband_compressor", "envelopeBoost", 1); // Pink BT
        expectParam(r, meta, "multiband_compressor", "slope", 3); // 24 dB/oct
        expectParam(r, meta, "multiband_compressor", "band1Enable", true);
        expectParam(r, meta, "multiband_compressor", "band1SplitFrequency", 200.0);
        expectParam(r, meta, "multiband_compressor", "band0AttackThreshold", -20.0);
        expectParam(r, meta, "multiband_compressor", "band0SidechainType", 0);
        expectParam(r, meta, "multiband_compressor", "band0SidechainMode", 1);
        expectParam(r, meta, "multiband_compressor", "band0SidechainPreamp", 0.0);
        expectParam(r, meta, "multiband_compressor", "band0CompressionMode", 1); // Upward
        expectParam(r, meta, "convolver", "targetSofaAzimuth", 30.0);
        expectParam(r, meta, "convolver", "targetSofaRadius", 2.0);
        JSONObject conv = r.effects.getJSONObject("convolver");
        check(conv.getJSONObject("texts").getString("kernelName").equals("room.irs"), "convolver kernelName text");
        JSONObject rn = r.effects.getJSONObject("noise_reduction");
        check(rn.getJSONObject("texts").getString("modelName").equals("mine.rnnn"), "rnnoise modelName text");
        check(rn.getJSONObject("params").getBoolean("useStandardModel") == false, "rnnoise useStandardModel false");
        expectParam(r, meta, "speech_processor", "enableVad", true);
        expectParam(r, meta, "speech_processor", "vadProbabilityStart", 50);
        expectParam(r, meta, "speech_processor", "vadProbabilityContinue", 80);
        expectParam(r, meta, "echo_canceller", "enableEchoCanceller", true);
        expectParam(r, meta, "echo_canceller", "enableAGC", true);
        expectParam(r, meta, "echo_canceller", "noiseSuppressionLevel", 2); // High
        expectParam(r, meta, "echo_canceller", "highPassFilterFullBand", false);
        expectParam(r, meta, "stereo_tools", "mlev", -2.0);
        expectParam(r, meta, "stereo_tools", "mpan", 0.5);
        expectParam(r, meta, "stereo_tools", "slev", 1.0);
        expectParam(r, meta, "stereo_tools", "sbal", -0.25);

        // ---- preset without output ----
        PresetImporter.Result noOut = PresetImporter.importUpstream(new JSONObject("{\"input\":{}}"), meta);
        check(!noOut.hasOutput, "no output flagged");

        // ---- user's real preset (optional) ----
        if (args.length > 1) {
            JSONObject real = new JSONObject(new String(Files.readAllBytes(Paths.get(args[1])), StandardCharsets.UTF_8));
            PresetImporter.Result rr = PresetImporter.importUpstream(real, meta);
            check(rr.hasOutput, "sample has output");
            check(rr.order.length() == 6, "sample order length 6, got " + rr.order.length());
            check(rr.warnings.isEmpty(), "sample warnings empty, got " + rr.warnings);
            System.out.println("sample order: " + rr.order);
            System.out.println("sample effects: " + rr.effects.keySet());
        }

        System.out.println("checks=" + checks + " failures=" + failures);
        if (failures != 0) {
            System.exit(1);
        }
        System.out.println("All PresetImporter tests passed.");
    }
}
