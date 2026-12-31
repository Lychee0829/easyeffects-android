package com.lychee0829.easyeffects;

import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Comparator;
import java.util.Deque;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Pure-Java importer for upstream EasyEffects' Equalizer APO and GraphicEQ formats.
 *
 * <p>The filter parsing, type mapping, parameter defaults and range handling are a 1:1 port of
 * the upstream C++ code in {@code src/equalizer_apo.cpp} / {@code src/equalizer_apo.hpp}:
 * Populated values are copied, defaults are taken from the upstream {@code APO_Band} struct,
 * and the {@code apply_apo_bands()} validation (frequency 10..24000 Hz, gain -36..36 dB,
 * Q 0.05..100) is mirrored at band-conversion time. On a validation failure the upstream
 * default is written instead and the affected APO band is disabled ("Off").</p>
 *
 * <p>In addition, the parser understands the documented EqualizerAPO configuration syntax that
 * upstream EasyEffects does not implement: {@code Channel:}, {@code Include:},
 * {@code If:/ElseIf:/Else:/EndIf:} with a small boolean expression evaluator, {@code #} comments
 * (also inline), and backslash line continuations. The GraphicEQ band conversion mirrors
 * upstream: every point becomes a Bell band with Q 4.36, default mode and slope, and only the
 * first 32 bands per channel are kept (with a warning instead of upstream's silent drop).</p>
 *
 * <p>No Android APIs are used here; the class only depends on {@code java.*}.</p>
 */
public final class ApoImporter {

    private ApoImporter() {
    }

    /** Engine limit from the equalizer effect metadata. */
    public static final int MAX_BANDS = 32;
    public static final int DEFAULT_SAMPLE_RATE = 48000;
    public static final int DEFAULT_INPUT_CHANNELS = 2;

    public static final float MIN_FREQUENCY = 10f;
    public static final float MAX_FREQUENCY = 24000f;
    public static final float MIN_GAIN = -36f;
    public static final float MAX_GAIN = 36f;
    public static final float MIN_Q = 0.05f;
    public static final float MAX_Q = 100f;
    /** Engine/upstream default band Q. */
    public static final float DEFAULT_Q = 4.36f;
    public static final float DEFAULT_FREQUENCY = 1000f;

    /** Enum labels of the equalizer effect metadata. */
    public static final List<String> TYPE_LABELS = Collections.unmodifiableList(Arrays.asList(
            "Off", "Bell", "Hi-pass", "Hi-shelf", "Lo-pass", "Lo-shelf",
            "Notch", "Resonance", "Allpass", "Bandpass", "Ladder-pass", "Ladder-rej"));
    public static final List<String> MODE_LABELS = Collections.unmodifiableList(Arrays.asList(
            "RLC (BT)", "RLC (MT)", "BWC (BT)", "BWC (MT)", "LRX (BT)", "LRX (MT)", "APO (DR)"));
    public static final List<String> SLOPE_LABELS = Collections.unmodifiableList(Arrays.asList(
            "x1", "x2", "x3", "x4"));

    /** Upstream writes "APO (DR)" (mode index 6) for every imported APO band. */
    public static final String APO_MODE_LABEL = "APO (DR)";
    /** Upstream resets the band mode for GraphicEQ imports, so the engine default is used. */
    public static final String DEFAULT_MODE_LABEL = "RLC (BT)";
    /** Upstream resets the slope for every imported band. */
    public static final String DEFAULT_SLOPE_LABEL = "x1";

    private static final int MAX_INCLUDE_DEPTH = 16;

    private static final float SQRT2 = (float) Math.sqrt(2.0);
    private static final float INV_SQRT2 = (float) (1.0 / Math.sqrt(2.0));
    private static final float SQRT2_OVER_3 = (float) (Math.sqrt(2.0) / 3.0);

    private static final Pattern RE_PREAMP = Pattern.compile(
            "preamp\\s*:\\s*([+-]?\\d+(?:\\.\\d+)?)\\s*db", Pattern.CASE_INSENSITIVE);
    private static final Pattern RE_FILTER_OFF = Pattern.compile(
            "filter\\s*\\d*\\s*:\\s*off\\s", Pattern.CASE_INSENSITIVE);
    private static final Pattern RE_FILTER_ON = Pattern.compile(
            "filter\\s*\\d*\\s*:\\s*on\\s+([a-z]+(?:\\s+(?:6|12)db)?)", Pattern.CASE_INSENSITIVE);
    private static final Pattern RE_FREQUENCY = Pattern.compile(
            "fc\\s+(\\d+(?:,\\d+)?(?:\\.\\d+)?)\\s*hz", Pattern.CASE_INSENSITIVE);
    private static final Pattern RE_GAIN = Pattern.compile(
            "gain\\s+([+-]?\\d+(?:\\.\\d+)?)\\s*db", Pattern.CASE_INSENSITIVE);
    private static final Pattern RE_QUALITY = Pattern.compile(
            "q\\s+(\\d+(?:\\.\\d+)?)", Pattern.CASE_INSENSITIVE);
    private static final Pattern RE_BANDWIDTH = Pattern.compile(
            "bw\\s+oct\\s+(\\d+(?:\\.\\d+)?)", Pattern.CASE_INSENSITIVE);
    private static final Pattern RE_GRAPHIC_EQ = Pattern.compile(
            "graphiceq\\s*:((?:\\s*\\d+(?:,\\d+)?(?:\\.\\d+)?\\s+[+-]?\\d+(?:\\.\\d+)?[ \\t]*(?:;|$))+)",
            Pattern.CASE_INSENSITIVE);
    private static final Pattern RE_GRAPHIC_EQ_POINT = Pattern.compile(
            "(\\d+(?:,\\d+)?(?:\\.\\d+)?)\\s+([+-]?\\d+(?:\\.\\d+)?)");

    private static final Pattern RE_INCLUDE = Pattern.compile(
            "^\\s*include\\s*:\\s*(.*)$", Pattern.CASE_INSENSITIVE);
    private static final Pattern RE_CHANNEL = Pattern.compile(
            "^\\s*channel\\s*:\\s*(.*)$", Pattern.CASE_INSENSITIVE);
    private static final Pattern RE_IF = Pattern.compile(
            "^\\s*if\\s*:\\s*(.*)$", Pattern.CASE_INSENSITIVE);
    private static final Pattern RE_ELSEIF = Pattern.compile(
            "^\\s*elseif\\s*:\\s*(.*)$", Pattern.CASE_INSENSITIVE);
    private static final Pattern RE_ELSE = Pattern.compile(
            "^\\s*else\\s*:?\\s*$", Pattern.CASE_INSENSITIVE);
    private static final Pattern RE_ENDIF = Pattern.compile(
            "^\\s*endif\\s*:?\\s*$", Pattern.CASE_INSENSITIVE);
    private static final Pattern RE_GRAPHIC_EQ_HINT = Pattern.compile(
            "^\\s*graphiceq\\s*:", Pattern.CASE_INSENSITIVE);
    private static final Pattern RE_FILTER_HINT = Pattern.compile(
            "^\\s*filter\\b", Pattern.CASE_INSENSITIVE);
    private static final Pattern RE_PREAMP_HINT = Pattern.compile(
            "^\\s*preamp\\b", Pattern.CASE_INSENSITIVE);
    private static final Pattern RE_COMMAND = Pattern.compile(
            "^\\s*([A-Za-z][A-Za-z0-9_]*)\\s*:");

    // ---------------------------------------------------------------------------------------------
    // Public API types
    // ---------------------------------------------------------------------------------------------

    /** Resolves an {@code Include:} file name to its text content; returns {@code null} if unknown. */
    public interface IncludeResolver {
        String resolve(String name);
    }

    /** Simple sink for writing equalizer effect parameters. */
    public interface ParamSink {
        void put(String key, Object value);
    }

    /** Optional parser settings (used by {@code If:} blocks and the per-channel band limit). */
    public static final class Options {
        public final int sampleRate;
        public final int inputChannels;
        public final int maxBands;

        public Options(int sampleRate, int inputChannels) {
            this(sampleRate, inputChannels, MAX_BANDS);
        }

        public Options(int sampleRate, int inputChannels, int maxBands) {
            this.sampleRate = sampleRate > 0 ? sampleRate : DEFAULT_SAMPLE_RATE;
            this.inputChannels = inputChannels > 0 ? inputChannels : DEFAULT_INPUT_CHANNELS;
            this.maxBands = Math.max(1, Math.min(MAX_BANDS, maxBands));
        }

        public static Options defaults() {
            return new Options(DEFAULT_SAMPLE_RATE, DEFAULT_INPUT_CHANNELS, MAX_BANDS);
        }
    }

    /** One equalizer band. Labels always match the enum labels of the equalizer effect metadata. */
    public static final class Band {
        public final float frequency;
        public final float gain;
        public final float q;
        /** Optional "BW Oct" value, or {@link Float#NaN} when the file did not specify one. */
        public final float width;
        public final String typeLabel;
        public final String modeLabel;
        public final String slopeLabel;
        public final boolean mute;
        public final boolean solo;

        public Band(float frequency, float gain, float q, float width, String typeLabel,
                    String modeLabel, String slopeLabel, boolean mute, boolean solo) {
            this.frequency = frequency;
            this.gain = gain;
            this.q = q;
            this.width = width;
            this.typeLabel = typeLabel;
            this.modeLabel = modeLabel;
            this.slopeLabel = slopeLabel;
            this.mute = mute;
            this.solo = solo;
        }

        @Override
        public String toString() {
            return "Band{freq=" + frequency + ", gain=" + gain + ", q=" + q + ", width=" + width
                    + ", type=" + typeLabel + ", mode=" + modeLabel + ", slope=" + slopeLabel
                    + ", mute=" + mute + ", solo=" + solo + "}";
        }
    }

    /** Result of parsing one configuration. */
    public static final class Result {
        /** True when at least one band was found (mirrors upstream's non-empty band check). */
        public final boolean success;
        /** True when at least one {@code GraphicEQ:} list was parsed. */
        public final boolean graphicEq;
        /** True when at least one {@code Filter:} line was parsed (including OFF and unknown types). */
        public final boolean apo;
        /** Bands for the left channel. Without any {@code Channel:} directive these apply to both. */
        public final List<Band> left;
        /** Bands for the right channel; may be empty even when {@link #hasRightChannel} is true. */
        public final List<Band> right;
        /** True when a {@code Channel:} directive selected the right channel (R/2/Both/all/"L R"). */
        public final boolean hasRightChannel;
        /**
         * Recommended engine splitChannels value: true whenever the file contained any
         * {@code Channel:} directive (even one selecting only L), because the channel routing
         * then has to be honoured. Without {@code Channel:} directives up to 32 bands are
         * imported into {@link #left} and the engine applies them to both channels.
         */
        public final boolean splitChannels;
        /** Left-channel preamp in dB (sum of applicable Preamp lines). No engine key exists for this. */
        public final float preamp;
        /** Right-channel preamp in dB (equal to preamp when no Channel directive was seen). */
        public final float preampRight;
        /** Non-fatal issues, e.g. unsupported commands, skipped bands or out-of-range values. */
        public final List<String> warnings;

        Result(boolean success, boolean graphicEq, boolean apo, List<Band> left, List<Band> right,
               boolean hasRightChannel, boolean splitChannels, float preamp, float preampRight,
               List<String> warnings) {
            this.success = success;
            this.graphicEq = graphicEq;
            this.apo = apo;
            this.left = Collections.unmodifiableList(new ArrayList<Band>(left));
            this.right = Collections.unmodifiableList(new ArrayList<Band>(right));
            this.hasRightChannel = hasRightChannel;
            this.splitChannels = splitChannels;
            this.preamp = preamp;
            this.preampRight = preampRight;
            this.warnings = Collections.unmodifiableList(new ArrayList<String>(warnings));
        }

        /** Number of bands per channel, i.e. the engine numBands value. */
        public int numBands() {
            return Math.max(left.size(), right.size());
        }

        /** Writes this result to an equalizer parameter sink. */
        public void applyTo(ParamSink sink) {
            ApoImporter.applyTo(this, sink);
        }

        /** Returns this result as an insertion-ordered map of equalizer parameter keys/values. */
        public Map<String, Object> toParamMap() {
            return ApoImporter.toParamMap(this);
        }

        @Override
        public String toString() {
            return "Result{success=" + success + ", apo=" + apo + ", graphicEq=" + graphicEq
                    + ", left=" + left.size() + ", right=" + right.size()
                    + ", hasRightChannel=" + hasRightChannel + ", splitChannels=" + splitChannels
                    + ", preamp=" + preamp + ", preampRight=" + preampRight
                    + ", warnings=" + warnings.size() + "}";
        }
    }

    // ---------------------------------------------------------------------------------------------
    // Entry points
    // ---------------------------------------------------------------------------------------------

    public static Result parse(String fileName, String content) {
        return parse(fileName, content, null, Options.defaults());
    }

    public static Result parse(String fileName, String content, IncludeResolver resolver) {
        return parse(fileName, content, resolver, Options.defaults());
    }

    public static Result parse(String fileName, String content, IncludeResolver resolver, Options options) {
        Options opt = options == null ? Options.defaults() : options;
        String displayName = (fileName == null || fileName.isEmpty()) ? "<input>" : fileName;
        State state = new State(opt, resolver);
        state.includeStack.push(normalizePath(displayName));
        if (content == null) {
            state.warnings.add("Configuration content is null");
        } else {
            parseContent(displayName, content, state);
        }
        return buildResult(state);
    }

    /**
     * Writes engine parameters for the given result:
     * {@code numBands}, {@code splitChannels}, and for each band slot {@code Gain}, {@code Frequency},
     * {@code Q}, {@code Type}, {@code Slope}, {@code Mute}, {@code Solo}, {@code Mode}.
     * Left keys are {@code bandN...}; when splitChannels is true the right channel uses
     * {@code rightBandN...} and slots without a band are written with Type "Off" (index 0).
     * Properties beyond the imported band count are left untouched (the native engine ignores
     * slots >= numBands). Preamp is exposed on the Result but has no equalizer metadata key.
     */
    public static void applyTo(Result result, ParamSink sink) {
        if (result == null || sink == null || !result.success) {
            return;
        }
        int bands = Math.max(1, Math.min(MAX_BANDS, result.numBands()));
        sink.put("numBands", Integer.valueOf(bands));
        sink.put("splitChannels", Boolean.valueOf(result.splitChannels));
        writeChannel(sink, "band", result.left, bands);
        if (result.splitChannels) {
            writeChannel(sink, "rightBand", result.right, bands);
        }
    }

    /** Convenience variant returning the same keys/values that {@link #applyTo} writes. */
    public static Map<String, Object> toParamMap(Result result) {
        final Map<String, Object> map = new LinkedHashMap<String, Object>();
        applyTo(result, new ParamSink() {
            @Override
            public void put(String key, Object value) {
                map.put(key, value);
            }
        });
        return map;
    }

    /**
     * Linearly interpolates a GraphicEQ gain at the given frequency over a list of
     * (Bell) point bands, linearly in log-frequency and flat outside the first/last point,
     * as documented for EqualizerAPO's GraphicEQ curve. The list is sorted by frequency
     * internally, so any order is accepted. The parser itself mirrors upstream and maps
     * each point directly to a Bell band without interpolation.
     */
    public static float interpolateGraphicEqGain(List<Band> bands, float frequency) {
        if (bands == null || bands.isEmpty()) {
            return 0f;
        }
        List<Band> sorted = new ArrayList<Band>(bands);
        Collections.sort(sorted, new Comparator<Band>() {
            @Override
            public int compare(Band a, Band b) {
                return Float.compare(a.frequency, b.frequency);
            }
        });
        Band first = sorted.get(0);
        if (frequency <= first.frequency) {
            return first.gain;
        }
        Band last = sorted.get(sorted.size() - 1);
        if (frequency >= last.frequency) {
            return last.gain;
        }
        for (int i = 1; i < sorted.size(); i++) {
            Band lo = sorted.get(i - 1);
            Band hi = sorted.get(i);
            if (frequency <= hi.frequency) {
                if (hi.frequency == lo.frequency) {
                    return hi.gain;
                }
                double t;
                if (lo.frequency > 0f && frequency > 0f) {
                    t = Math.log(frequency / (double) lo.frequency)
                            / Math.log(hi.frequency / (double) lo.frequency);
                } else {
                    t = (frequency - lo.frequency) / (double) (hi.frequency - lo.frequency);
                }
                return (float) (lo.gain + t * (hi.gain - lo.gain));
            }
        }
        return last.gain;
    }

    private static void writeChannel(ParamSink sink, String prefix, List<Band> bands, int count) {
        for (int i = 0; i < count; i++) {
            if (i < bands.size()) {
                Band b = bands.get(i);
                sink.put(prefix + i + "Gain", Float.valueOf(b.gain));
                sink.put(prefix + i + "Frequency", Float.valueOf(b.frequency));
                sink.put(prefix + i + "Q", Float.valueOf(b.q));
                sink.put(prefix + i + "Type", Integer.valueOf(labelIndex(TYPE_LABELS, b.typeLabel)));
                sink.put(prefix + i + "Slope", Integer.valueOf(labelIndex(SLOPE_LABELS, b.slopeLabel)));
                sink.put(prefix + i + "Mute", Boolean.valueOf(b.mute));
                sink.put(prefix + i + "Solo", Boolean.valueOf(b.solo));
                sink.put(prefix + i + "Mode", Integer.valueOf(labelIndex(MODE_LABELS, b.modeLabel)));
                if (!Float.isNaN(b.width) && b.width > 0f) {
                    sink.put(prefix + i + "Width", Float.valueOf(b.width));
                }
            } else {
                sink.put(prefix + i + "Type", Integer.valueOf(0));
            }
        }
    }

    private static int labelIndex(List<String> labels, String label) {
        if (label != null) {
            int idx = labels.indexOf(label);
            if (idx >= 0) {
                return idx;
            }
        }
        return 0;
    }

    // ---------------------------------------------------------------------------------------------
    // Upstream filter types
    // ---------------------------------------------------------------------------------------------

    private enum ApoFilter {
        OFF, PK, MODAL, PEQ, LP, LPQ, HP, HPQ, BP, LS, LSC, LS_6DB, LS_12DB,
        HS, HSC, HS_6DB, HS_12DB, NO, AP, UNKNOWN
    }

    private static ApoFilter parseApoFilter(String type) {
        if ("OFF".equals(type)) return ApoFilter.OFF;
        if ("PK".equals(type)) return ApoFilter.PK;
        if ("MODAL".equals(type)) return ApoFilter.MODAL;
        if ("PEQ".equals(type)) return ApoFilter.PEQ;
        if ("LP".equals(type)) return ApoFilter.LP;
        if ("LPQ".equals(type)) return ApoFilter.LPQ;
        if ("HP".equals(type)) return ApoFilter.HP;
        if ("HPQ".equals(type)) return ApoFilter.HPQ;
        if ("BP".equals(type)) return ApoFilter.BP;
        if ("LS".equals(type)) return ApoFilter.LS;
        if ("LSC".equals(type)) return ApoFilter.LSC;
        if ("LS 6DB".equals(type)) return ApoFilter.LS_6DB;
        if ("LS 12DB".equals(type)) return ApoFilter.LS_12DB;
        if ("HS".equals(type)) return ApoFilter.HS;
        if ("HSC".equals(type)) return ApoFilter.HSC;
        if ("HS 6DB".equals(type)) return ApoFilter.HS_6DB;
        if ("HS 12DB".equals(type)) return ApoFilter.HS_12DB;
        if ("NO".equals(type)) return ApoFilter.NO;
        if ("AP".equals(type)) return ApoFilter.AP;
        return ApoFilter.UNKNOWN;
    }

    /** Mirrors upstream's ApoToEqualizerFilter mapping; UNKNOWN becomes Off. */
    private static String equalizerTypeLabel(ApoFilter filter) {
        switch (filter) {
            case OFF:
                return "Off";
            case PK:
            case MODAL:
            case PEQ:
                return "Bell";
            case LP:
            case LPQ:
                return "Lo-pass";
            case HP:
            case HPQ:
                return "Hi-pass";
            case BP:
                return "Bandpass";
            case LS:
            case LSC:
            case LS_6DB:
            case LS_12DB:
                return "Lo-shelf";
            case HS:
            case HSC:
            case HS_6DB:
            case HS_12DB:
                return "Hi-shelf";
            case NO:
                return "Notch";
            case AP:
                return "Allpass";
            case UNKNOWN:
            default:
                return "Off";
        }
    }

    // ---------------------------------------------------------------------------------------------
    // Internal parse state
    // ---------------------------------------------------------------------------------------------

    private static final class RawBand {
        float frequency = DEFAULT_FREQUENCY;
        float gain = 0f;
        float q = INV_SQRT2;
        float width = Float.NaN;
        String typeLabel = "Off";
        String modeLabel = APO_MODE_LABEL;
        String slopeLabel = DEFAULT_SLOPE_LABEL;
        boolean mute = false;
        boolean solo = false;
    }

    private static final class State {
        final Options options;
        final IncludeResolver resolver;
        final List<RawBand> left = new ArrayList<RawBand>();
        final List<RawBand> right = new ArrayList<RawBand>();
        final List<String> warnings = new ArrayList<String>();
        final Deque<String> includeStack = new ArrayDeque<String>();

        boolean anyApoFilter;
        boolean anyGraphicEq;
        boolean anyChannelDirective;
        boolean rightChannelUsed;

        // Channel scope. Before any Channel: directive filters go to left only (upstream mirrors
        // left to both channels when splitChannels is false) and preamps apply to both sides.
        boolean explicitChannel;
        boolean channelLeft = true;
        boolean channelRight = false;

        float preampLeft;
        float preampRight;

        State(Options options, IncludeResolver resolver) {
            this.options = options;
            this.resolver = resolver;
        }

        void warn(String fileName, int lineNumber, String message) {
            String file = (fileName == null || fileName.isEmpty()) ? "<input>" : fileName;
            if (lineNumber > 0) {
                warnings.add(file + ":" + lineNumber + ": " + message);
            } else {
                warnings.add(file + ": " + message);
            }
        }
    }

    private static final class LogicalLine {
        final String text;
        final int lineNumber;

        LogicalLine(String text, int lineNumber) {
            this.text = text;
            this.lineNumber = lineNumber;
        }
    }

    private static final class IfFrame {
        final int lineNumber;
        final boolean parentActive;
        boolean taken;
        boolean active;

        IfFrame(int lineNumber, boolean parentActive, boolean condition) {
            this.lineNumber = lineNumber;
            this.parentActive = parentActive;
            this.taken = condition;
            this.active = parentActive && condition;
        }
    }

    // ---------------------------------------------------------------------------------------------
    // Line processing
    // ---------------------------------------------------------------------------------------------

    private static List<LogicalLine> buildLogicalLines(String content) {
        List<LogicalLine> out = new ArrayList<LogicalLine>();
        String text = content;
        if (text.startsWith("\uFEFF")) {
            text = text.substring(1);
        }
        String[] physical = text.split("\\r\\n|\\n|\\r", -1);
        StringBuilder pending = new StringBuilder();
        int pendingLine = 0;
        for (int i = 0; i < physical.length; i++) {
            String line = physical[i];
            if (pending.length() == 0) {
                String lead = line.trim();
                if (lead.startsWith("#")) {
                    continue;
                }
                pendingLine = i + 1;
            }
            String rtrimmed = rtrim(line);
            boolean continuation = rtrimmed.endsWith("\\");
            if (continuation) {
                String piece = rtrimmed.substring(0, rtrimmed.length() - 1);
                appendPiece(pending, piece);
                continue;
            }
            String logical;
            if (pending.length() > 0) {
                appendPiece(pending, line);
                logical = pending.toString();
                pending.setLength(0);
            } else {
                logical = line;
            }
            out.add(new LogicalLine(logical, pendingLine));
        }
        if (pending.length() > 0) {
            out.add(new LogicalLine(pending.toString(), pendingLine));
        }
        return out;
    }

    private static void appendPiece(StringBuilder pending, String piece) {
        if (pending.length() > 0 && piece.length() > 0
                && !Character.isWhitespace(pending.charAt(pending.length() - 1))
                && !Character.isWhitespace(piece.charAt(0))) {
            pending.append(' ');
        }
        pending.append(piece);
    }

    private static String rtrim(String s) {
        int end = s.length();
        while (end > 0 && Character.isWhitespace(s.charAt(end - 1))) {
            end--;
        }
        return s.substring(0, end);
    }

    /** Removes '#' comments outside quotes (a '#' at line start or after whitespace). */
    private static String stripInlineComment(String line) {
        char quote = 0;
        for (int i = 0; i < line.length(); i++) {
            char c = line.charAt(i);
            if (quote != 0) {
                if (c == quote) {
                    quote = 0;
                }
                continue;
            }
            if (c == '"' || c == '\'') {
                quote = c;
                continue;
            }
            if (c == '#' && (i == 0 || Character.isWhitespace(line.charAt(i - 1)))) {
                return line.substring(0, i);
            }
        }
        return line;
    }

    private static void parseContent(String fileName, String content, State state) {
        Deque<IfFrame> ifStack = new ArrayDeque<IfFrame>();
        for (LogicalLine logicalLine : buildLogicalLines(content)) {
            String line = stripInlineComment(logicalLine.text).trim();
            if (line.isEmpty()) {
                continue;
            }
            int lineNo = logicalLine.lineNumber;
            Matcher m;

            // Conditional directives are always tracked, even inside inactive blocks.
            if ((m = RE_IF.matcher(line)).matches()) {
                boolean parentActive = isActive(ifStack);
                boolean condition = false;
                String expr = m.group(1).trim();
                if (parentActive) {
                    condition = evaluateCondition(expr, state, fileName, lineNo);
                }
                ifStack.push(new IfFrame(lineNo, parentActive, condition));
                continue;
            }
            if ((m = RE_ELSEIF.matcher(line)).matches()) {
                if (ifStack.isEmpty()) {
                    state.warn(fileName, lineNo, "ElseIf without a matching If; line ignored");
                    continue;
                }
                IfFrame frame = ifStack.peek();
                String expr = m.group(1).trim();
                if (!frame.parentActive || frame.taken) {
                    frame.active = false;
                } else {
                    boolean condition = evaluateCondition(expr, state, fileName, lineNo);
                    frame.active = condition;
                    frame.taken = condition;
                }
                continue;
            }
            if (RE_ELSE.matcher(line).matches()) {
                if (ifStack.isEmpty()) {
                    state.warn(fileName, lineNo, "Else without a matching If; line ignored");
                    continue;
                }
                IfFrame frame = ifStack.peek();
                frame.active = frame.parentActive && !frame.taken;
                frame.taken = true;
                continue;
            }
            if (RE_ENDIF.matcher(line).matches()) {
                if (ifStack.isEmpty()) {
                    state.warn(fileName, lineNo, "EndIf without a matching If; line ignored");
                    continue;
                }
                ifStack.pop();
                continue;
            }

            if (!isActive(ifStack)) {
                continue;
            }

            // Include:
            if ((m = RE_INCLUDE.matcher(line)).matches()) {
                handleInclude(fileName, lineNo, m.group(1), state);
                continue;
            }

            // Channel:
            if ((m = RE_CHANNEL.matcher(line)).matches()) {
                handleChannel(fileName, lineNo, m.group(1), state);
                continue;
            }

            // GraphicEQ:
            List<RawBand> graphicBands = parseGraphicEqLine(line);
            if (graphicBands != null) {
                state.anyGraphicEq = true;
                if (hasBandTarget(state)) {
                    for (int i = 0; i < graphicBands.size(); i++) {
                        addBand(graphicBands.get(i), state);
                    }
                } else {
                    state.warn(fileName, lineNo,
                            "GraphicEQ band ignored: no supported channel is selected");
                }
                continue;
            }
            if (RE_GRAPHIC_EQ_HINT.matcher(line).find()) {
                state.warn(fileName, lineNo, "Malformed GraphicEQ line ignored");
                continue;
            }

            // Filter:
            RawBand band = new RawBand();
            ApoFilter filter = parseFilterLine(line, band, state, fileName, lineNo);
            if (filter != null) {
                state.anyApoFilter = true;
                if (hasBandTarget(state)) {
                    addBand(band, state);
                } else {
                    state.warn(fileName, lineNo,
                            "Filter band ignored: no supported channel is selected");
                }
                continue;
            }

            // Preamp:
            Float preamp = parsePreamp(line);
            if (preamp != null) {
                if (hasBandTarget(state)) {
                    applyPreamp(preamp.floatValue(), state);
                } else {
                    state.warn(fileName, lineNo,
                            "Preamp ignored: no supported channel is selected");
                }
                continue;
            }

            // Diagnostics for the remaining lines.
            if (RE_FILTER_HINT.matcher(line).find()) {
                state.warn(fileName, lineNo, "Malformed filter line ignored");
                continue;
            }
            if (RE_PREAMP_HINT.matcher(line).find()) {
                state.warn(fileName, lineNo, "Malformed preamp line ignored");
                continue;
            }
            Matcher command = RE_COMMAND.matcher(line);
            if (command.find()) {
                state.warn(fileName, lineNo,
                        "Unsupported command '" + command.group(1) + "' ignored");
            } else {
                String preview = line.length() > 120 ? line.substring(0, 120) + "..." : line;
                state.warn(fileName, lineNo, "Unrecognized line ignored: " + preview);
            }
        }

        while (!ifStack.isEmpty()) {
            IfFrame frame = ifStack.pop();
            state.warn(fileName, frame.lineNumber, "If block was not closed by EndIf");
        }
    }

    private static boolean isActive(Deque<IfFrame> ifStack) {
        return ifStack.isEmpty() || ifStack.peek().active;
    }

    private static boolean hasBandTarget(State state) {
        return !state.explicitChannel || state.channelLeft || state.channelRight;
    }

    private static void addBand(RawBand band, State state) {
        if (state.explicitChannel) {
            if (state.channelLeft) {
                state.left.add(band);
            }
            if (state.channelRight) {
                state.right.add(band);
            }
        } else {
            state.left.add(band);
        }
    }

    private static void applyPreamp(float value, State state) {
        if (!state.explicitChannel) {
            state.preampLeft += value;
            state.preampRight += value;
        } else {
            if (state.channelLeft) {
                state.preampLeft += value;
            }
            if (state.channelRight) {
                state.preampRight += value;
            }
        }
    }

    private static void handleChannel(String fileName, int lineNo, String argument, State state) {
        String arg = argument.trim();
        boolean left = false;
        boolean right = false;
        if (!arg.isEmpty()) {
            String[] tokens = arg.split("\\s+");
            for (int i = 0; i < tokens.length; i++) {
                String t = tokens[i].toLowerCase(Locale.ROOT);
                if ("l".equals(t) || "1".equals(t) || "left".equals(t)) {
                    left = true;
                } else if ("r".equals(t) || "2".equals(t) || "right".equals(t)) {
                    right = true;
                } else if ("both".equals(t) || "all".equals(t)) {
                    left = true;
                    right = true;
                } else {
                    state.warn(fileName, lineNo, "Unsupported channel '" + tokens[i] + "' ignored");
                }
            }
        } else {
            state.warn(fileName, lineNo, "Channel: no channel specified");
        }
        state.explicitChannel = true;
        state.channelLeft = left;
        state.channelRight = right;
        state.anyChannelDirective = true;
        if (right) {
            state.rightChannelUsed = true;
        }
    }

    private static Float parsePreamp(String line) {
        Matcher m = RE_PREAMP.matcher(line);
        if (!m.find()) {
            return null;
        }
        return parseNumber(m.group(1));
    }

    private static Float parseNumber(String text) {
        try {
            return Float.valueOf(Float.parseFloat(text.replace(",", "")));
        } catch (NumberFormatException e) {
            return null;
        }
    }

    // ---------------------------------------------------------------------------------------------
    // APO filter parsing (port of parse_apo_config_line)
    // ---------------------------------------------------------------------------------------------

    private static ApoFilter parseFilterLine(String line, RawBand band, State state,
                                             String fileName, int lineNo) {
        Matcher off = RE_FILTER_OFF.matcher(line);
        Matcher on = RE_FILTER_ON.matcher(line);
        ApoFilter type;
        String rawType = null;
        if (off.find()) {
            type = ApoFilter.OFF;
        } else if (on.find()) {
            rawType = on.group(1).replaceAll("\\s+", " ").trim().toUpperCase(Locale.ROOT);
            type = parseApoFilter(rawType);
        } else {
            return null;
        }

        band.typeLabel = equalizerTypeLabel(type);
        band.modeLabel = APO_MODE_LABEL;
        band.slopeLabel = DEFAULT_SLOPE_LABEL;

        if (type == ApoFilter.UNKNOWN) {
            state.warn(fileName, lineNo,
                    "Unsupported filter type '" + rawType + "'; band type set to Off");
        }

        parseFrequency(line, band, state, fileName, lineNo);

        boolean qParsed = false;
        switch (type) {
            case PK:
            case MODAL:
            case PEQ:
                parseGain(line, band, state, fileName, lineNo);
                qParsed = parseQuality(line, band, state, fileName, lineNo);
                break;
            case LP:
            case HP:
                break;
            case LPQ:
            case HPQ:
                qParsed = parseQuality(line, band, state, fileName, lineNo);
                break;
            case LS:
            case HS:
                parseGain(line, band, state, fileName, lineNo);
                band.q = 2f / 3f;
                break;
            case LSC:
            case HSC:
                parseGain(line, band, state, fileName, lineNo);
                qParsed = parseQuality(line, band, state, fileName, lineNo);
                break;
            case LS_6DB:
                parseGain(line, band, state, fileName, lineNo);
                band.frequency *= 2f / 3f;
                band.q = SQRT2_OVER_3;
                break;
            case LS_12DB:
                parseGain(line, band, state, fileName, lineNo);
                band.frequency *= 1.5f;
                break;
            case HS_6DB:
                parseGain(line, band, state, fileName, lineNo);
                band.frequency /= INV_SQRT2;
                band.q = SQRT2_OVER_3;
                break;
            case HS_12DB:
                parseGain(line, band, state, fileName, lineNo);
                band.frequency *= INV_SQRT2;
                break;
            case NO:
                band.q = 100f / 3f;
                break;
            case BP:
                qParsed = parseQuality(line, band, state, fileName, lineNo);
                break;
            case AP:
                // Upstream forces q = 0 here; the range check later resets it to the default Q.
                band.q = 0f;
                break;
            case OFF:
            case UNKNOWN:
            default:
                parseGain(line, band, state, fileName, lineNo);
                qParsed = parseQuality(line, band, state, fileName, lineNo);
                break;
        }

        Matcher bandwidth = RE_BANDWIDTH.matcher(line);
        if (bandwidth.find()) {
            Float width = parseNumber(bandwidth.group(1));
            if (width != null) {
                band.width = width.floatValue();
                if (!qParsed && bandwidthUsesQ(type)) {
                    state.warn(fileName, lineNo,
                            "BW Oct is not converted by the upstream importer; Q uses the filter default ("
                                    + band.q + ")");
                }
            }
        }
        return type;
    }

    private static boolean bandwidthUsesQ(ApoFilter type) {
        switch (type) {
            case PK:
            case MODAL:
            case PEQ:
            case LPQ:
            case HPQ:
            case LSC:
            case HSC:
            case BP:
            case OFF:
            case UNKNOWN:
                return true;
            default:
                return false;
        }
    }

    private static void parseFrequency(String line, RawBand band, State state,
                                       String fileName, int lineNo) {
        Matcher m = RE_FREQUENCY.matcher(line);
        if (m.find()) {
            Float value = parseNumber(m.group(1));
            if (value != null) {
                band.frequency = value.floatValue();
            } else {
                state.warn(fileName, lineNo, "Invalid frequency value; using default");
            }
        }
    }

    private static void parseGain(String line, RawBand band, State state,
                                  String fileName, int lineNo) {
        Matcher m = RE_GAIN.matcher(line);
        if (m.find()) {
            Float value = parseNumber(m.group(1));
            if (value != null) {
                band.gain = value.floatValue();
            } else {
                state.warn(fileName, lineNo, "Invalid gain value; using default");
            }
        }
    }

    private static boolean parseQuality(String line, RawBand band, State state,
                                        String fileName, int lineNo) {
        Matcher m = RE_QUALITY.matcher(line);
        if (!m.find()) {
            return false;
        }
        Float value = parseNumber(m.group(1));
        if (value != null) {
            band.q = value.floatValue();
        } else {
            state.warn(fileName, lineNo, "Invalid Q value; using default");
        }
        return true;
    }

    // ---------------------------------------------------------------------------------------------
    // GraphicEQ parsing (port of parse_graphiceq_config)
    // ---------------------------------------------------------------------------------------------

    private static List<RawBand> parseGraphicEqLine(String line) {
        Matcher matcher = RE_GRAPHIC_EQ.matcher(line);
        if (!matcher.find()) {
            return null;
        }
        Matcher point = RE_GRAPHIC_EQ_POINT.matcher(matcher.group(1));
        List<RawBand> bands = new ArrayList<RawBand>();
        while (point.find()) {
            Float frequency = parseNumber(point.group(1));
            Float gain = parseNumber(point.group(2));
            if (frequency == null || gain == null) {
                continue;
            }
            RawBand band = new RawBand();
            band.frequency = frequency.floatValue();
            band.gain = gain.floatValue();
            band.q = DEFAULT_Q;
            band.width = Float.NaN;
            band.typeLabel = "Bell";
            band.modeLabel = DEFAULT_MODE_LABEL;
            band.slopeLabel = DEFAULT_SLOPE_LABEL;
            band.mute = false;
            band.solo = false;
            bands.add(band);
        }
        return bands;
    }

    // ---------------------------------------------------------------------------------------------
    // Include handling
    // ---------------------------------------------------------------------------------------------

    private static void handleInclude(String fileName, int lineNo, String argument, State state) {
        String include = argument.trim();
        if (include.length() >= 2
                && ((include.startsWith("\"") && include.endsWith("\""))
                || (include.startsWith("'") && include.endsWith("'")))) {
            include = include.substring(1, include.length() - 1).trim();
        }
        if (include.isEmpty()) {
            state.warn(fileName, lineNo, "Include: missing file name");
            return;
        }
        if (state.resolver == null) {
            state.warn(fileName, lineNo,
                    "Include '" + include + "' could not be resolved: no resolver provided");
            return;
        }
        String resolvedName = resolveRelative(fileName, include);
        String content = null;
        String usedName = resolvedName;
        try {
            content = state.resolver.resolve(resolvedName);
            if (content == null && !resolvedName.equals(include)) {
                usedName = include;
                content = state.resolver.resolve(include);
            }
        } catch (RuntimeException e) {
            state.warn(fileName, lineNo,
                    "Include '" + include + "' failed to resolve: " + e.getMessage());
            return;
        }
        if (content == null) {
            state.warn(fileName, lineNo, "Include '" + include + "' not found; ignored");
            return;
        }
        String canonical = normalizePath(usedName);
        if (state.includeStack.contains(canonical)) {
            state.warn(fileName, lineNo, "Include cycle detected for '" + include + "'; ignored");
            return;
        }
        if (state.includeStack.size() >= MAX_INCLUDE_DEPTH) {
            state.warn(fileName, lineNo, "Include nesting too deep for '" + include + "'; ignored");
            return;
        }
        state.includeStack.push(canonical);
        try {
            parseContent(usedName, content, state);
        } finally {
            state.includeStack.pop();
        }
    }

    private static String resolveRelative(String currentFile, String includeName) {
        String include = includeName.replace('\\', '/');
        if (include.startsWith("/") || (include.length() >= 2 && include.charAt(1) == ':')) {
            return normalizePath(include);
        }
        String current = currentFile == null ? "" : currentFile.replace('\\', '/');
        int slash = current.lastIndexOf('/');
        if (slash < 0) {
            return normalizePath(include);
        }
        return normalizePath(current.substring(0, slash + 1) + include);
    }

    private static String normalizePath(String path) {
        String p = path.replace('\\', '/');
        boolean absolute = p.startsWith("/");
        String[] parts = p.split("/");
        List<String> stack = new ArrayList<String>();
        for (int i = 0; i < parts.length; i++) {
            String part = parts[i];
            if (part.isEmpty() || ".".equals(part)) {
                continue;
            }
            if ("..".equals(part)) {
                if (!stack.isEmpty() && !"..".equals(stack.get(stack.size() - 1))) {
                    stack.remove(stack.size() - 1);
                } else if (!absolute) {
                    stack.add("..");
                }
            } else {
                stack.add(part);
            }
        }
        StringBuilder sb = new StringBuilder();
        if (absolute) {
            sb.append('/');
        }
        for (int i = 0; i < stack.size(); i++) {
            if (i > 0) {
                sb.append('/');
            }
            sb.append(stack.get(i));
        }
        if (sb.length() == 0) {
            return absolute ? "/" : ".";
        }
        return sb.toString();
    }

    // ---------------------------------------------------------------------------------------------
    // If: condition evaluation (documented EqualizerAPO syntax)
    // ---------------------------------------------------------------------------------------------

    private static boolean evaluateCondition(String expression, State state,
                                             String fileName, int lineNo) {
        String expr = expression.trim();
        if (expr.isEmpty()) {
            state.warn(fileName, lineNo, "If condition is empty; treated as false");
            return false;
        }
        try {
            ExprParser parser = new ExprParser(tokenize(expr), state.options);
            Object value = parser.parseOr();
            if (!parser.atEnd()) {
                throw new IllegalArgumentException("unexpected token '" + parser.peek() + "'");
            }
            return truthy(value);
        } catch (RuntimeException e) {
            state.warn(fileName, lineNo,
                    "Unsupported If condition '" + expr + "': " + e.getMessage());
            return false;
        }
    }

    private static boolean truthy(Object value) {
        if (value instanceof Boolean) {
            return ((Boolean) value).booleanValue();
        }
        if (value instanceof Double) {
            return ((Double) value).doubleValue() != 0.0;
        }
        return false;
    }

    private static double numeric(Object value) {
        if (value instanceof Double) {
            return ((Double) value).doubleValue();
        }
        throw new IllegalArgumentException("expected a number");
    }

    private static List<String> tokenize(String input) {
        List<String> tokens = new ArrayList<String>();
        int i = 0;
        int n = input.length();
        while (i < n) {
            char c = input.charAt(i);
            if (Character.isWhitespace(c)) {
                i++;
                continue;
            }
            if (Character.isDigit(c) || c == '.') {
                int start = i;
                boolean dot = false;
                while (i < n) {
                    char d = input.charAt(i);
                    if (Character.isDigit(d)) {
                        i++;
                    } else if (d == '.' && !dot) {
                        dot = true;
                        i++;
                    } else {
                        break;
                    }
                }
                if (i == start || (i == start + 1 && input.charAt(start) == '.')) {
                    throw new IllegalArgumentException("invalid number");
                }
                tokens.add(input.substring(start, i));
                continue;
            }
            if (Character.isLetter(c) || c == '_') {
                int start = i;
                while (i < n && (Character.isLetterOrDigit(input.charAt(i))
                        || input.charAt(i) == '_')) {
                    i++;
                }
                tokens.add(input.substring(start, i).toLowerCase(Locale.ROOT));
                continue;
            }
            if (i + 1 < n) {
                String two = input.substring(i, i + 2);
                if (two.equals("==") || two.equals("!=") || two.equals("<=")
                        || two.equals(">=") || two.equals("&&") || two.equals("||")) {
                    tokens.add(two);
                    i += 2;
                    continue;
                }
            }
            if (c == '&') {
                tokens.add("&&");
                i++;
                continue;
            }
            if (c == '|') {
                tokens.add("||");
                i++;
                continue;
            }
            if (c == '<' || c == '>' || c == '!' || c == '(' || c == ')' || c == '-' || c == '+') {
                tokens.add(String.valueOf(c));
                i++;
                continue;
            }
            throw new IllegalArgumentException("unexpected character '" + c + "'");
        }
        return tokens;
    }

    private static final class ExprParser {
        private final List<String> tokens;
        private final Options options;
        private int pos;

        ExprParser(List<String> tokens, Options options) {
            this.tokens = tokens;
            this.options = options;
        }

        boolean atEnd() {
            return pos >= tokens.size();
        }

        String peek() {
            return atEnd() ? "" : tokens.get(pos);
        }

        private boolean match(String symbol) {
            if (!atEnd() && peek().equals(symbol)) {
                pos++;
                return true;
            }
            return false;
        }

        private boolean matchKeyword(String keyword) {
            if (!atEnd() && peek().equals(keyword)) {
                pos++;
                return true;
            }
            return false;
        }

        Object parseOr() {
            Object left = parseAnd();
            while (match("||") || matchKeyword("or")) {
                Object right = parseAnd();
                left = Boolean.valueOf(truthy(left) || truthy(right));
            }
            return left;
        }

        Object parseAnd() {
            Object left = parseNot();
            while (match("&&") || matchKeyword("and")) {
                Object right = parseNot();
                left = Boolean.valueOf(truthy(left) && truthy(right));
            }
            return left;
        }

        Object parseNot() {
            if (match("!") || matchKeyword("not")) {
                return Boolean.valueOf(!truthy(parseNot()));
            }
            return parseComparison();
        }

        Object parseComparison() {
            Object left = parsePrimary();
            if (atEnd()) {
                return left;
            }
            String op = peek();
            if (!(op.equals("==") || op.equals("!=") || op.equals("<") || op.equals(">")
                    || op.equals("<=") || op.equals(">="))) {
                return left;
            }
            pos++;
            Object right = parsePrimary();
            if (op.equals("==") || op.equals("!=")) {
                boolean equal;
                if (left instanceof Boolean || right instanceof Boolean) {
                    equal = truthy(left) == truthy(right);
                } else {
                    equal = numeric(left) == numeric(right);
                }
                return Boolean.valueOf(op.equals("==") ? equal : !equal);
            }
            double a = numeric(left);
            double b = numeric(right);
            if (op.equals("<")) return Boolean.valueOf(a < b);
            if (op.equals(">")) return Boolean.valueOf(a > b);
            if (op.equals("<=")) return Boolean.valueOf(a <= b);
            return Boolean.valueOf(a >= b);
        }

        Object parsePrimary() {
            if (match("(")) {
                Object value = parseOr();
                if (!match(")")) {
                    throw new IllegalArgumentException("missing ')'");
                }
                return value;
            }
            if (match("-")) {
                return Double.valueOf(-numeric(parsePrimary()));
            }
            if (match("+")) {
                return Double.valueOf(numeric(parsePrimary()));
            }
            if (atEnd()) {
                throw new IllegalArgumentException("unexpected end of expression");
            }
            String token = tokens.get(pos++);
            if (token.equals("true")) {
                return Boolean.TRUE;
            }
            if (token.equals("false")) {
                return Boolean.FALSE;
            }
            if (Character.isDigit(token.charAt(0)) || token.charAt(0) == '.') {
                try {
                    return Double.valueOf(Double.parseDouble(token));
                } catch (NumberFormatException e) {
                    throw new IllegalArgumentException("invalid number '" + token + "'");
                }
            }
            if (token.equals("samplerate")) {
                return Double.valueOf(options.sampleRate);
            }
            if (token.equals("inputchannelcount") || token.equals("outputchannelcount")) {
                return Double.valueOf(options.inputChannels);
            }
            throw new IllegalArgumentException("unsupported variable '" + token + "'");
        }
    }

    // ---------------------------------------------------------------------------------------------
    // Band conversion / validation (port of apply_apo_bands)
    // ---------------------------------------------------------------------------------------------

    private static Result buildResult(State state) {
        List<Band> left = buildBands(state.left, "L", state);
        List<Band> right = buildBands(state.right, "R", state);
        boolean success = !state.left.isEmpty() || !state.right.isEmpty();
        if (!success) {
            state.warnings.add("No filter or GraphicEQ bands found");
        }
        boolean hasRight = state.rightChannelUsed || !right.isEmpty();
        boolean split = state.anyChannelDirective || !right.isEmpty();
        return new Result(success, state.anyGraphicEq, state.anyApoFilter, left, right,
                hasRight, split, state.preampLeft, state.preampRight, state.warnings);
    }

    private static List<Band> buildBands(List<RawBand> raw, String channel, State state) {
        int limit = state.options.maxBands;
        if (raw.size() > limit) {
            state.warnings.add("Channel " + channel + ": " + (raw.size() - limit)
                    + " band(s) beyond the " + limit + "-band limit were ignored");
        }
        int count = Math.min(raw.size(), limit);
        List<Band> out = new ArrayList<Band>(count);
        for (int n = 0; n < count; n++) {
            RawBand rb = raw.get(n);
            float frequency = rb.frequency;
            String typeLabel = rb.typeLabel;
            if (!(frequency >= MIN_FREQUENCY && frequency <= MAX_FREQUENCY)) {
                state.warnings.add("Channel " + channel + " band " + (n + 1) + ": frequency "
                        + frequency + " Hz is outside [" + MIN_FREQUENCY + ", " + MAX_FREQUENCY
                        + "]; band set to Off with default frequency");
                frequency = defaultFrequency(n);
                typeLabel = "Off";
            }
            float gain = rb.gain;
            if (!(gain >= MIN_GAIN && gain <= MAX_GAIN)) {
                state.warnings.add("Channel " + channel + " band " + (n + 1) + ": gain "
                        + gain + " dB is outside [" + MIN_GAIN + ", " + MAX_GAIN
                        + "]; gain reset to 0");
                gain = 0f;
            }
            float q = rb.q;
            if (!(q >= MIN_Q && q <= MAX_Q)) {
                state.warnings.add("Channel " + channel + " band " + (n + 1) + ": Q " + q
                        + " is outside [" + MIN_Q + ", " + MAX_Q + "]; Q reset to " + DEFAULT_Q);
                q = DEFAULT_Q;
            }
            out.add(new Band(frequency, gain, q, rb.width, typeLabel, rb.modeLabel,
                    rb.slopeLabel, rb.mute, rb.solo));
        }
        return out;
    }

    /** Upstream metadata default frequency for band n: 22.4 * (18058.4 / 22.4)^(n / 31). */
    public static float defaultFrequency(int bandIndex) {
        int n = Math.max(0, Math.min(MAX_BANDS - 1, bandIndex));
        return (float) (22.4 * Math.pow(18058.4 / 22.4, n / 31.0));
    }
}
