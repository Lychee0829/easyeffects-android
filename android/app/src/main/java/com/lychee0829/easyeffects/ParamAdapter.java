package com.lychee0829.easyeffects;

import android.content.Context;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.view.KeyEvent;
import android.view.LayoutInflater;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.EditorInfo;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.Spinner;
import android.widget.TextView;
import androidx.annotation.NonNull;
import androidx.recyclerview.widget.RecyclerView;
import com.google.android.material.slider.Slider;
import com.google.android.material.switchmaterial.SwitchMaterial;
import com.google.android.material.textfield.TextInputEditText;
import com.google.android.material.textfield.TextInputLayout;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.TreeMap;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * Builds the parameter list of one effect page from assets/metadata.json and the current state.
 * Handles bool/enum/number/text rows, equalizer band grouping and multiband grouping.
 */
final class ParamAdapter extends RecyclerView.Adapter<RecyclerView.ViewHolder> {
    interface Listener {
        void onParamChanged(String key);
    }

    private static final int TYPE_SECTION = 0;
    private static final int TYPE_BOOL = 1;
    private static final int TYPE_ENUM = 2;
    private static final int TYPE_NUMBER = 3;
    private static final int TYPE_TEXT = 4;
    private static final Pattern EQ_BAND = Pattern.compile("^(right)?[Bb]and(\\d+)(.+)$");
    private static final Pattern MB_BAND = Pattern.compile("^band(\\d+)(.+)$");
    private static final long TEXT_DEBOUNCE_MS = 600L;

    private final Context ctx;
    private final JSONObject meta;
    private final String effectId;
    private final JSONObject state;
    private final JSONObject effMeta;
    private final Listener listener;
    private final android.os.Handler handler = StateIo.MAIN;
    private final List<Row> rows = new ArrayList<>();

    ParamAdapter(Context ctx, JSONObject meta, String effectId, JSONObject state, Listener listener) {
        this.ctx = ctx;
        this.meta = meta;
        this.effectId = effectId;
        this.state = state;
        this.effMeta = StateRepository.effectMeta(meta, effectId);
        this.listener = listener;
        rebuild();
    }

    static final class Row {
        int type;
        String section;
        JSONObject param;
        String key;
        String textName;
        boolean indented;
    }

    void rebuild() {
        rows.clear();
        if (effMeta != null) {
            JSONArray params = effMeta.optJSONArray("params");
            if ("equalizer".equals(effectId)) {
                buildEqualizer(params);
            } else if ("multiband_compressor".equals(effectId) || "multiband_gate".equals(effectId)) {
                buildMultiband(params);
            } else {
                if (params != null && params.length() > 0) {
                    addSection(Tr.t(ctx, "General"));
                    for (int i = 0; i < params.length(); i++) {
                        addParamRow(params.optJSONObject(i), false);
                    }
                }
            }
            JSONArray texts = effMeta.optJSONArray("textParams");
            if (texts != null && texts.length() > 0) {
                addSection(Tr.t(ctx, "Text parameters"));
                for (int i = 0; i < texts.length(); i++) {
                    String name = textParamName(texts.opt(i));
                    if (name != null && !name.isEmpty()) {
                        Row r = new Row();
                        r.type = TYPE_TEXT;
                        r.textName = name;
                        rows.add(r);
                    }
                }
            }
        }
        notifyDataSetChanged();
    }

    private static String textParamName(Object o) {
        if (o instanceof JSONObject) {
            return ((JSONObject) o).optString("name", "");
        }
        return o == null ? "" : String.valueOf(o);
    }

    private void buildEqualizer(JSONArray params) {
        List<JSONObject> general = new ArrayList<>();
        Map<Integer, List<JSONObject>> left = new TreeMap<>();
        Map<Integer, List<JSONObject>> right = new TreeMap<>();
        if (params != null) {
            for (int i = 0; i < params.length(); i++) {
                JSONObject p = params.optJSONObject(i);
                if (p == null) {
                    continue;
                }
                String key = p.optString("key");
                Matcher m = EQ_BAND.matcher(key);
                if (m.matches()) {
                    int idx;
                    try {
                        idx = Integer.parseInt(m.group(2));
                    } catch (NumberFormatException e) {
                        continue;
                    }
                    Map<Integer, List<JSONObject>> target = m.group(1) != null ? right : left;
                    List<JSONObject> list = target.get(idx);
                    if (list == null) {
                        list = new ArrayList<>();
                        target.put(idx, list);
                    }
                    list.add(p);
                } else {
                    general.add(p);
                }
            }
        }
        if (!general.isEmpty()) {
            addSection(Tr.t(ctx, "General"));
            for (JSONObject p : general) {
                addParamRow(p, false);
            }
        }
        JSONObject effParams = effectParams();
        int numBands = (int) Math.round(UiUtil.readNumber(effParams, "numBands", 32.0));
        numBands = Math.max(1, Math.min(32, numBands));
        boolean split = UiUtil.readBool(effParams.opt("splitChannels"), false);
        for (int i = 0; i < numBands; i++) {
            List<JSONObject> l = left.get(i);
            if (l != null && !l.isEmpty()) {
                addSection(Tr.t(ctx, "Band") + " " + (i + 1));
                for (JSONObject p : l) {
                    addParamRow(p, true);
                }
            }
            if (split) {
                List<JSONObject> r = right.get(i);
                if (r != null && !r.isEmpty()) {
                    addSection(Tr.t(ctx, "Band") + " " + (i + 1) + " \u2014 " + Tr.t(ctx, "Right channel"));
                    for (JSONObject p : r) {
                        addParamRow(p, true);
                    }
                }
            }
        }
    }

    private void buildMultiband(JSONArray params) {
        List<JSONObject> general = new ArrayList<>();
        Map<Integer, List<JSONObject>> bands = new TreeMap<>();
        JSONArray arr = params != null ? params : new JSONArray();
        int splitIndex = arr.length();
        for (int i = 0; i < arr.length(); i++) {
            JSONObject p = arr.optJSONObject(i);
            if (p != null && p.optString("key").startsWith("band0")) {
                splitIndex = i;
                break;
            }
        }
        for (int i = 0; i < arr.length(); i++) {
            JSONObject p = arr.optJSONObject(i);
            if (p == null) {
                continue;
            }
            String key = p.optString("key");
            Matcher m = MB_BAND.matcher(key);
            boolean isTop = i < splitIndex;
            if (!isTop && m.matches()) {
                int idx;
                try {
                    idx = Integer.parseInt(m.group(1));
                } catch (NumberFormatException e) {
                    continue;
                }
                List<JSONObject> list = bands.get(idx);
                if (list == null) {
                    list = new ArrayList<>();
                    bands.put(idx, list);
                }
                list.add(p);
            } else {
                general.add(p);
            }
        }
        if (!general.isEmpty()) {
            addSection(Tr.t(ctx, "General"));
            for (JSONObject p : general) {
                addParamRow(p, false);
            }
        }
        for (Map.Entry<Integer, List<JSONObject>> en : bands.entrySet()) {
            addSection(Tr.t(ctx, "Band") + " " + (en.getKey() + 1));
            for (JSONObject p : en.getValue()) {
                addParamRow(p, true);
            }
        }
    }

    private void addSection(String title) {
        Row r = new Row();
        r.type = TYPE_SECTION;
        r.section = title;
        rows.add(r);
    }

    private void addParamRow(JSONObject p, boolean indented) {
        if (p == null || p.optString("key").isEmpty()) {
            return;
        }
        String kind = p.optString("kind");
        Row r = new Row();
        if ("bool".equals(kind)) {
            r.type = TYPE_BOOL;
        } else if ("enum".equals(kind)) {
            r.type = TYPE_ENUM;
        } else if ("int".equals(kind) || "float".equals(kind)) {
            r.type = TYPE_NUMBER;
        } else {
            return;
        }
        r.param = p;
        r.key = p.optString("key");
        r.indented = indented;
        rows.add(r);
    }

    // ------------------------------------------------------------------ JSON helpers

    private static void jsonPut(JSONObject o, String key, Object value) {
        if (o == null) {
            return;
        }
        try {
            o.put(key, value);
        } catch (JSONException ignored) {
        }
    }

    private JSONObject effectState() {
        JSONObject effects = state.optJSONObject("effects");
        if (effects == null) {
            effects = new JSONObject();
            jsonPut(state, "effects", effects);
        }
        JSONObject e = effects.optJSONObject(effectId);
        if (e == null) {
            e = new JSONObject();
            jsonPut(effects, effectId, e);
        }
        return e;
    }

    private JSONObject effectParams() {
        JSONObject e = effectState();
        JSONObject p = e.optJSONObject("params");
        if (p == null) {
            p = new JSONObject();
            jsonPut(e, "params", p);
        }
        return p;
    }

    private JSONObject effectTexts() {
        JSONObject e = effectState();
        JSONObject t = e.optJSONObject("texts");
        if (t == null) {
            t = new JSONObject();
            jsonPut(e, "texts", t);
        }
        return t;
    }

    // ------------------------------------------------------------------ adapter plumbing

    @Override
    public int getItemCount() {
        return rows.size();
    }

    @Override
    public int getItemViewType(int position) {
        return rows.get(position).type;
    }

    @NonNull
    @Override
    public RecyclerView.ViewHolder onCreateViewHolder(@NonNull ViewGroup parent, int viewType) {
        LayoutInflater inf = LayoutInflater.from(ctx);
        switch (viewType) {
            case TYPE_SECTION:
                return new SectionHolder(inf.inflate(R.layout.item_param_section, parent, false));
            case TYPE_BOOL:
                return new BoolHolder(inf.inflate(R.layout.item_param_bool, parent, false));
            case TYPE_ENUM:
                return new EnumHolder(inf.inflate(R.layout.item_param_enum, parent, false));
            case TYPE_NUMBER:
                return new NumberHolder(inf.inflate(R.layout.item_param_number, parent, false));
            default:
                return new TextHolder(inf.inflate(R.layout.item_param_text, parent, false));
        }
    }

    @Override
    public void onBindViewHolder(@NonNull RecyclerView.ViewHolder holder, int position) {
        Row row = rows.get(position);
        if (holder instanceof SectionHolder) {
            ((SectionHolder) holder).text.setText(row.section);
        } else if (holder instanceof BoolHolder) {
            bindBool((BoolHolder) holder, row);
        } else if (holder instanceof EnumHolder) {
            bindEnum((EnumHolder) holder, row);
        } else if (holder instanceof NumberHolder) {
            bindNumber((NumberHolder) holder, row);
        } else if (holder instanceof TextHolder) {
            bindText((TextHolder) holder, row);
        }
    }

    @Override
    public void onViewRecycled(@NonNull RecyclerView.ViewHolder holder) {
        if (holder instanceof NumberHolder) {
            NumberHolder h = (NumberHolder) holder;
            if (h.sliderListener != null) {
                h.slider.removeOnChangeListener(h.sliderListener);
                h.sliderListener = null;
            }
            h.currentRow = null;
        } else if (holder instanceof TextHolder) {
            TextHolder h = (TextHolder) holder;
            cancelPending(h);
            if (h.watcher != null) {
                h.input.removeTextChangedListener(h.watcher);
                h.watcher = null;
            }
            h.currentRow = null;
        } else if (holder instanceof EnumHolder) {
            ((EnumHolder) holder).spinner.setOnItemSelectedListener(null);
        }
        super.onViewRecycled(holder);
    }

    private void indentRow(View v, boolean indented) {
        int start = UiUtil.dp(ctx, indented ? 30 : 12);
        int vPad = UiUtil.dp(ctx, 5);
        v.setPaddingRelative(start, vPad, UiUtil.dp(ctx, 16), vPad);
    }

    // ------------------------------------------------------------------ bool

    private void bindBool(BoolHolder holder, final Row row) {
        final JSONObject p = row.param;
        holder.label.setText(Tr.t(ctx, p.optString("label", row.key)));
        final boolean def = p.optDouble("def", 0.0) != 0.0;
        boolean cur = UiUtil.readBool(effectParams().opt(row.key), def);
        holder.sw.setOnCheckedChangeListener(null);
        holder.sw.setChecked(cur);
        holder.sw.setOnCheckedChangeListener((buttonView, isChecked) -> {
            JSONObject params = effectParams();
            boolean old = UiUtil.readBool(params.opt(row.key), def);
            if (old == isChecked) {
                return;
            }
            jsonPut(params, row.key, Boolean.valueOf(isChecked));
            listener.onParamChanged(row.key);
        });
        indentRow(holder.itemView, row.indented);
    }

    // ------------------------------------------------------------------ enum

    private void bindEnum(final EnumHolder holder, final Row row) {
        final JSONObject p = row.param;
        JSONArray labels = p.optJSONArray("enumLabels");
        int n = labels == null ? 0 : labels.length();
        String[] items = new String[n];
        for (int i = 0; i < n; i++) {
            items[i] = Tr.t(ctx, labels.optString(i, ""));
        }
        ArrayAdapter<String> adapter = new ArrayAdapter<>(ctx, android.R.layout.simple_spinner_item, items);
        adapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        holder.label.setText(Tr.t(ctx, p.optString("label", row.key)));
        holder.spinner.setOnItemSelectedListener(null);
        holder.spinner.setAdapter(adapter);
        int cur = UiUtil.readEnum(p, effectParams(), row.key);
        holder.ignore = true;
        holder.spinner.setSelection(cur, false);
        holder.spinner.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override
            public void onItemSelected(AdapterView<?> parent, View view, int position, long id) {
                if (holder.ignore) {
                    return;
                }
                int old = UiUtil.readEnum(row.param, effectParams(), row.key);
                if (position == old) {
                    return;
                }
                jsonPut(effectParams(), row.key, Integer.valueOf(position));
                listener.onParamChanged(row.key);
            }

            @Override
            public void onNothingSelected(AdapterView<?> parent) {
            }
        });
        holder.spinner.post(() -> holder.ignore = false);
        indentRow(holder.itemView, row.indented);
    }

    // ------------------------------------------------------------------ number

    private void bindNumber(final NumberHolder holder, final Row row) {
        final JSONObject p = row.param;
        final boolean isInt = "int".equals(p.optString("kind"));
        final double min = p.optDouble("min", 0.0);
        final double max = p.optDouble("max", 0.0);
        final double def = p.optDouble("def", 0.0);
        final double step = p.optDouble("step", 0.01);
        final boolean log = p.optBoolean("logScale", false);
        double cur = UiUtil.readNumber(effectParams(), row.key, def);
        cur = UiUtil.quantize(cur, min, max, isInt, step);
        holder.label.setText(Tr.t(ctx, p.optString("label", row.key)));
        holder.value.setText(UiUtil.formatNumber(cur, isInt, step));
        String unit = p.optString("unit", "");
        if (unit.isEmpty()) {
            holder.unit.setVisibility(View.GONE);
        } else {
            holder.unit.setVisibility(View.VISIBLE);
            holder.unit.setText(Tr.t(ctx, unit));
        }
        holder.currentRow = row;
        indentRow(holder.itemView, row.indented);

        boolean fixed = !(max > min);
        if (fixed) {
            holder.slider.setVisibility(View.GONE);
            holder.inputLayout.setVisibility(View.GONE);
            if (holder.sliderListener != null) {
                holder.slider.removeOnChangeListener(holder.sliderListener);
                holder.sliderListener = null;
            }
            return;
        }
        holder.slider.setVisibility(View.VISIBLE);
        holder.inputLayout.setVisibility(View.VISIBLE);
        holder.input.setEnabled(true);
        holder.input.setInputType(isInt
                ? InputType.TYPE_CLASS_NUMBER | InputType.TYPE_NUMBER_FLAG_SIGNED
                : InputType.TYPE_CLASS_NUMBER | InputType.TYPE_NUMBER_FLAG_DECIMAL | InputType.TYPE_NUMBER_FLAG_SIGNED);
        holder.input.setText(UiUtil.formatNumber(cur, isInt, step));

        if (holder.sliderListener != null) {
            holder.slider.removeOnChangeListener(holder.sliderListener);
        }
        holder.binding = true;
        holder.slider.setValue(UiUtil.valueToSlider(cur, min, max, log));
        holder.sliderListener = new Slider.OnChangeListener() {
            @Override
            public void onValueChange(@NonNull Slider slider, float value, boolean fromUser) {
                if (holder.binding || !fromUser) {
                    return;
                }
                Row r = holder.currentRow;
                if (r == null) {
                    return;
                }
                double raw = UiUtil.sliderToValue(value, min, max, log);
                double v = UiUtil.quantize(raw, min, max, isInt, step);
                double curNow = UiUtil.quantize(UiUtil.readNumber(effectParams(), r.key, def), min, max, isInt, step);
                if (Math.abs(v - curNow) < 1e-9) {
                    return;
                }
                jsonPut(effectParams(), r.key, isInt ? (Object) Long.valueOf(Math.round(v)) : (Object) Double.valueOf(v));
                if (holder.currentRow == r) {
                    holder.value.setText(UiUtil.formatNumber(v, isInt, step));
                    holder.input.setText(UiUtil.formatNumber(v, isInt, step));
                    holder.input.setSelection(holder.input.getText() != null ? holder.input.getText().length() : 0);
                }
                listener.onParamChanged(r.key);
            }
        };
        holder.slider.addOnChangeListener(holder.sliderListener);
        holder.binding = false;

        holder.input.setOnFocusChangeListener((v, hasFocus) -> {
            if (!hasFocus) {
                commitNumberFromText(holder, row);
            }
        });
        holder.input.setOnEditorActionListener((v, actionId, event) -> {
            boolean enter = actionId == EditorInfo.IME_ACTION_DONE
                    || (event != null && event.getKeyCode() == KeyEvent.KEYCODE_ENTER
                    && event.getAction() == KeyEvent.ACTION_DOWN);
            if (enter) {
                commitNumberFromText(holder, row);
                holder.input.clearFocus();
                return true;
            }
            return false;
        });
    }

    private void commitNumberFromText(NumberHolder holder, Row row) {
        JSONObject p = row.param;
        boolean isInt = "int".equals(p.optString("kind"));
        double min = p.optDouble("min", 0.0);
        double max = p.optDouble("max", 0.0);
        double def = p.optDouble("def", 0.0);
        double step = p.optDouble("step", 0.01);
        boolean log = p.optBoolean("logScale", false);
        double cur = UiUtil.quantize(UiUtil.readNumber(effectParams(), row.key, def), min, max, isInt, step);
        String text = holder.input.getText() == null ? "" : holder.input.getText().toString().trim();
        double raw;
        try {
            raw = Double.parseDouble(text);
        } catch (NumberFormatException e) {
            if (holder.currentRow == row) {
                holder.input.setText(UiUtil.formatNumber(cur, isInt, step));
            }
            return;
        }
        double v = UiUtil.quantize(raw, min, max, isInt, step);
        if (Math.abs(v - cur) >= 1e-9) {
            jsonPut(effectParams(), row.key, isInt ? (Object) Long.valueOf(Math.round(v)) : (Object) Double.valueOf(v));
        } else {
            v = cur;
        }
        if (holder.currentRow == row) {
            holder.value.setText(UiUtil.formatNumber(v, isInt, step));
            holder.input.setText(UiUtil.formatNumber(v, isInt, step));
            if (holder.sliderListener != null) {
                holder.binding = true;
                holder.slider.setValue(UiUtil.valueToSlider(v, min, max, log));
                holder.binding = false;
            }
        }
        if (Math.abs(v - cur) >= 1e-9) {
            listener.onParamChanged(row.key);
        }
    }

    // ------------------------------------------------------------------ text

    private void bindText(final TextHolder holder, final Row row) {
        holder.label.setText(Tr.t(ctx, row.textName));
        holder.currentRow = row;
        cancelPending(holder);
        if (holder.watcher != null) {
            holder.input.removeTextChangedListener(holder.watcher);
        }
        holder.binding = true;
        String text = effectTexts().optString(row.textName, "");
        holder.input.setText(text);
        holder.input.setSelection(text.length());
        holder.watcher = new TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence s, int start, int count, int after) {
            }

            @Override
            public void onTextChanged(CharSequence s, int start, int before, int count) {
            }

            @Override
            public void afterTextChanged(final Editable s) {
                if (holder.binding) {
                    return;
                }
                cancelPending(holder);
                final Row r = holder.currentRow;
                if (r == null) {
                    return;
                }
                final String value = s == null ? "" : s.toString();
                holder.pending = new Runnable() {
                    @Override
                    public void run() {
                        holder.pending = null;
                        if (holder.currentRow == r) {
                            commitTextValue(r, value);
                        } else {
                            commitTextValue(r, value);
                        }
                    }
                };
                handler.postDelayed(holder.pending, TEXT_DEBOUNCE_MS);
            }
        };
        holder.input.addTextChangedListener(holder.watcher);
        holder.binding = false;
        holder.input.setOnFocusChangeListener((v, hasFocus) -> {
            if (!hasFocus) {
                cancelPending(holder);
                commitTextValue(row, holder.input.getText() == null ? "" : holder.input.getText().toString());
            }
        });
        holder.input.setOnEditorActionListener((v, actionId, event) -> {
            boolean enter = actionId == EditorInfo.IME_ACTION_DONE
                    || (event != null && event.getKeyCode() == KeyEvent.KEYCODE_ENTER
                    && event.getAction() == KeyEvent.ACTION_DOWN);
            if (enter) {
                cancelPending(holder);
                commitTextValue(row, holder.input.getText() == null ? "" : holder.input.getText().toString());
                holder.input.clearFocus();
                return true;
            }
            return false;
        });
        indentRow(holder.itemView, row.indented);
    }

    private void commitTextValue(Row row, String value) {
        JSONObject texts = effectTexts();
        String old = texts.optString(row.textName, "");
        if (old.equals(value)) {
            return;
        }
        jsonPut(texts, row.textName, value);
        listener.onParamChanged("text:" + row.textName);
    }

    private void cancelPending(TextHolder holder) {
        if (holder.pending != null) {
            handler.removeCallbacks(holder.pending);
            holder.pending = null;
        }
    }

    // ------------------------------------------------------------------ holders

    static final class SectionHolder extends RecyclerView.ViewHolder {
        final TextView text;

        SectionHolder(View v) {
            super(v);
            text = v.findViewById(R.id.sectionText);
        }
    }

    static final class BoolHolder extends RecyclerView.ViewHolder {
        final TextView label;
        final SwitchMaterial sw;

        BoolHolder(View v) {
            super(v);
            label = v.findViewById(R.id.boolLabel);
            sw = v.findViewById(R.id.boolSwitch);
        }
    }

    static final class EnumHolder extends RecyclerView.ViewHolder {
        final TextView label;
        final Spinner spinner;
        boolean ignore;

        EnumHolder(View v) {
            super(v);
            label = v.findViewById(R.id.enumLabel);
            spinner = v.findViewById(R.id.enumSpinner);
        }
    }

    static final class NumberHolder extends RecyclerView.ViewHolder {
        final TextView label;
        final TextView value;
        final TextView unit;
        final Slider slider;
        final TextInputLayout inputLayout;
        final TextInputEditText input;
        Slider.OnChangeListener sliderListener;
        Row currentRow;
        boolean binding;

        NumberHolder(View v) {
            super(v);
            label = v.findViewById(R.id.numberLabel);
            value = v.findViewById(R.id.numberValue);
            unit = v.findViewById(R.id.numberUnit);
            slider = v.findViewById(R.id.numberSlider);
            inputLayout = v.findViewById(R.id.numberInputLayout);
            input = v.findViewById(R.id.numberInput);
        }
    }

    static final class TextHolder extends RecyclerView.ViewHolder {
        final TextView label;
        final TextInputEditText input;
        TextWatcher watcher;
        Runnable pending;
        Row currentRow;
        boolean binding;

        TextHolder(View v) {
            super(v);
            label = v.findViewById(R.id.textParamLabel);
            input = v.findViewById(R.id.textParamInput);
        }
    }
}
