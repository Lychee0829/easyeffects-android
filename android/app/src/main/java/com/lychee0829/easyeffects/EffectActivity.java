package com.lychee0829.easyeffects;

import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.OpenableColumns;
import android.text.InputType;
import android.view.Menu;
import android.view.MenuItem;
import android.view.View;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;
import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.appcompat.app.AppCompatActivity;
import androidx.recyclerview.widget.LinearLayoutManager;
import androidx.recyclerview.widget.RecyclerView;
import com.google.android.material.appbar.MaterialToolbar;
import com.google.android.material.button.MaterialButton;
import com.google.android.material.dialog.MaterialAlertDialogBuilder;
import com.google.android.material.switchmaterial.SwitchMaterial;
import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * Full-screen settings page for one effect: description/note, enable/bypass switches, the
 * parameter list, importers for APO/EQ configs, convolution kernels and RNNoise models, and
 * the live level meters read from the HAL's meters.json.
 */
public class EffectActivity extends AppCompatActivity implements StateSaver.Listener {
    public static final String EXTRA_EFFECT_ID = "effect_id";

    private static final long APPLY_DELAY_MS = 350L;
    private static final long METER_POLL_MS = 500L;
    private static final int PICK_APO = 1;
    private static final int PICK_KERNEL = 2;
    private static final int PICK_MODEL = 3;

    private JSONObject meta;
    private JSONObject state;
    private String effectId;
    private JSONObject effMeta;
    private JSONObject effectState;
    private ParamAdapter paramAdapter;
    private StateSaver saver;
    private int loadGeneration;
    private int pendingPick;
    private boolean resumed;
    private boolean meterPolling;

    private TextView statusView;
    private TextView descriptionText;
    private TextView noteText;
    private TextView includeHintText;
    private TextView metersTitle;
    private SwitchMaterial enabledSwitch;
    private SwitchMaterial bypassSwitch;
    private LinearLayout apoImportBox;
    private LinearLayout kernelImportBox;
    private LinearLayout modelImportBox;
    private LinearLayout meterContainer;
    private RecyclerView paramList;

    private final Map<String, TextView> meterViews = new LinkedHashMap<>();
    private final Handler handler = new Handler(Looper.getMainLooper());

    private final ActivityResultLauncher<String[]> picker = registerForActivityResult(
            new ActivityResultContracts.OpenDocument(), uri -> {
                if (uri != null) {
                    onPicked(uri, pendingPick);
                }
            });

    private final Runnable meterTick = new Runnable() {
        @Override
        public void run() {
            if (!meterPolling || !resumed || isFinishing() || isDestroyed()) {
                return;
            }
            StateIo.EXEC.execute(new Runnable() {
                @Override
                public void run() {
                    final String text = StateRepository.readMeters();
                    StateIo.MAIN.post(new Runnable() {
                        @Override
                        public void run() {
                            if (!isFinishing() && !isDestroyed() && resumed) {
                                updateMeters(text);
                            }
                        }
                    });
                }
            });
            handler.postDelayed(this, METER_POLL_MS);
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        effectId = getIntent().getStringExtra(EXTRA_EFFECT_ID);
        if (effectId == null || effectId.isEmpty()) {
            finish();
            return;
        }
        setContentView(R.layout.activity_effect);
        MaterialToolbar toolbar = findViewById(R.id.toolbar);
        setSupportActionBar(toolbar);
        if (getSupportActionBar() != null) {
            getSupportActionBar().setDisplayHomeAsUpEnabled(true);
        }

        descriptionText = findViewById(R.id.descriptionText);
        noteText = findViewById(R.id.noteText);
        includeHintText = findViewById(R.id.includeHintText);
        metersTitle = findViewById(R.id.metersTitle);
        enabledSwitch = findViewById(R.id.enabledSwitch);
        bypassSwitch = findViewById(R.id.bypassSwitch);
        apoImportBox = findViewById(R.id.apoImportBox);
        kernelImportBox = findViewById(R.id.kernelImportBox);
        modelImportBox = findViewById(R.id.modelImportBox);
        meterContainer = findViewById(R.id.meterContainer);
        paramList = findViewById(R.id.paramList);
        statusView = findViewById(R.id.statusView);
        paramList.setLayoutManager(new LinearLayoutManager(this));

        enabledSwitch.setText(Tr.t(this, "Enabled"));
        bypassSwitch.setText(Tr.t(this, "Bypass"));
        metersTitle.setText(Tr.t(this, "Meters"));
        ((MaterialButton) findViewById(R.id.importApoButton)).setText(Tr.t(this, "Import APO/GraphicEQ"));
        ((MaterialButton) findViewById(R.id.pasteApoButton)).setText(Tr.t(this, "Paste configuration"));
        ((MaterialButton) findViewById(R.id.importKernelButton)).setText(Tr.t(this, "Import convolution kernel"));
        ((MaterialButton) findViewById(R.id.importModelButton)).setText(Tr.t(this, "Import RNNoise model"));

        saver = new StateSaver(this);

        findViewById(R.id.importApoButton).setOnClickListener(v -> {
            if (state == null) {
                return;
            }
            pendingPick = PICK_APO;
            picker.launch(new String[]{"*/*"});
        });
        findViewById(R.id.pasteApoButton).setOnClickListener(v -> {
            if (state != null) {
                showPasteApoDialog();
            }
        });
        findViewById(R.id.importKernelButton).setOnClickListener(v -> {
            if (state == null) {
                return;
            }
            pendingPick = PICK_KERNEL;
            picker.launch(new String[]{"*/*"});
        });
        findViewById(R.id.importModelButton).setOnClickListener(v -> {
            if (state == null) {
                return;
            }
            pendingPick = PICK_MODEL;
            picker.launch(new String[]{"*/*"});
        });

        loadState();
    }

    @Override
    protected void onResume() {
        super.onResume();
        resumed = true;
        startMeterPolling();
    }

    @Override
    protected void onPause() {
        if (saver != null) {
            saver.flush();
        }
        resumed = false;
        meterPolling = false;
        handler.removeCallbacks(meterTick);
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        handler.removeCallbacksAndMessages(null);
        if (saver != null) {
            saver.flush();
        }
        super.onDestroy();
    }

    @Override
    public boolean onSupportNavigateUp() {
        finish();
        return true;
    }

    @Override
    public boolean onCreateOptionsMenu(Menu menu) {
        getMenuInflater().inflate(R.menu.menu_effect, menu);
        return true;
    }

    @Override
    public boolean onPrepareOptionsMenu(Menu menu) {
        MenuItem item = menu.findItem(R.id.action_language);
        if (item != null) {
            item.setTitle(Tr.t(this, "Language"));
        }
        return super.onPrepareOptionsMenu(menu);
    }

    @Override
    public boolean onOptionsItemSelected(MenuItem item) {
        if (item.getItemId() == R.id.action_language) {
            LanguageDialog.show(this);
            return true;
        }
        return super.onOptionsItemSelected(item);
    }

    private void loadState() {
        final int generation = ++loadGeneration;
        setStatus(Tr.t(this, "Loading..."));
        final Context app = getApplicationContext();
        StateIo.EXEC.execute(new Runnable() {
            @Override
            public void run() {
                JSONObject loadedMeta = null;
                JSONObject loadedState = null;
                String err = null;
                try {
                    loadedMeta = StateRepository.metadata(app);
                    loadedState = StateRepository.loadState(app);
                } catch (Exception e) {
                    err = msg(e);
                }
                if (loadedMeta != null && loadedState == null) {
                    try {
                        loadedState = StateRepository.defaultState(loadedMeta);
                    } catch (Exception ignored) {
                    }
                }
                final JSONObject fm = loadedMeta;
                final JSONObject fs = loadedState;
                final String ferr = err;
                StateIo.MAIN.post(new Runnable() {
                    @Override
                    public void run() {
                        if (isFinishing() || isDestroyed() || generation != loadGeneration) {
                            return;
                        }
                        if (fm == null || fs == null) {
                            setStatus(Tr.t(EffectActivity.this, "Load failed") + ": "
                                    + (ferr == null ? "" : ferr));
                            return;
                        }
                        meta = fm;
                        state = fs;
                        bindAll();
                        if (ferr != null) {
                            setStatus(Tr.t(EffectActivity.this, "Load failed") + ": " + ferr);
                        } else {
                            setStatus("");
                        }
                    }
                });
            }
        });
    }

    private void bindAll() {
        effMeta = StateRepository.effectMeta(meta, effectId);
        if (effMeta == null) {
            setStatus(Tr.t(this, "Error") + ": unknown effect " + effectId);
            return;
        }
        JSONObject effects = state.optJSONObject("effects");
        if (effects == null) {
            effects = new JSONObject();
            try {
                state.put("effects", effects);
            } catch (JSONException ignored) {
            }
        }
        effectState = effects.optJSONObject(effectId);
        if (effectState == null) {
            try {
                effectState = StateRepository.defaultEffectState(effMeta, false);
                effects.put(effectId, effectState);
            } catch (Exception ignored) {
            }
        }
        if (getSupportActionBar() != null) {
            getSupportActionBar().setTitle(Tr.t(this, effMeta.optString("name", effectId)));
        }
        descriptionText.setText(Tr.t(this, effMeta.optString("description", "")));
        String note = effMeta.optString("note", "");
        if (note.isEmpty()) {
            noteText.setVisibility(View.GONE);
        } else {
            noteText.setText(Tr.t(this, note));
            noteText.setVisibility(View.VISIBLE);
        }
        boolean isEq = "equalizer".equals(effectId);
        apoImportBox.setVisibility(isEq ? View.VISIBLE : View.GONE);
        includeHintText.setVisibility(isEq ? View.VISIBLE : View.GONE);
        includeHintText.setText(Tr.t(this, "Include files are read from /data/local/tmp/easyeffects/apo"));
        kernelImportBox.setVisibility("convolver".equals(effectId) ? View.VISIBLE : View.GONE);
        modelImportBox.setVisibility("noise_reduction".equals(effectId) ? View.VISIBLE : View.GONE);

        paramAdapter = new ParamAdapter(this, meta, effectId, state, key -> {
            setStatus(Tr.t(this, "Saving..."));
            saver.schedule(state, APPLY_DELAY_MS);
        });
        paramList.setAdapter(paramAdapter);
        refreshEffectState();
        setupMeters();
        startMeterPolling();
    }

    private void refreshEffectState() {
        if (state == null) {
            return;
        }
        JSONObject effects = state.optJSONObject("effects");
        effectState = effects == null ? null : effects.optJSONObject(effectId);
        if (effectState == null) {
            return;
        }
        enabledSwitch.setOnCheckedChangeListener(null);
        bypassSwitch.setOnCheckedChangeListener(null);
        enabledSwitch.setChecked(UiUtil.readBool(effectState.opt("enabled"), false));
        bypassSwitch.setChecked(UiUtil.readBool(effectState.opt("bypass"), false));
        wiredSwitches();
    }

    private void wiredSwitches() {
        enabledSwitch.setOnCheckedChangeListener((buttonView, isChecked) -> {
            if (effectState == null) {
                return;
            }
            try {
                effectState.put("enabled", isChecked);
            } catch (JSONException ignored) {
            }
            setStatus(Tr.t(this, "Saving..."));
            saver.schedule(state, APPLY_DELAY_MS);
        });
        bypassSwitch.setOnCheckedChangeListener((buttonView, isChecked) -> {
            if (effectState == null) {
                return;
            }
            try {
                effectState.put("bypass", isChecked);
            } catch (JSONException ignored) {
            }
            setStatus(Tr.t(this, "Saving..."));
            saver.schedule(state, APPLY_DELAY_MS);
        });
    }

    private void saveNow() {
        if (saver != null && state != null) {
            saver.schedule(state, 0L);
            saver.flush();
        }
    }

    // ------------------------------------------------------------------ meters

    private void setupMeters() {
        meterViews.clear();
        meterContainer.removeAllViews();
        JSONArray meters = effMeta == null ? null : effMeta.optJSONArray("meters");
        if (meters == null || meters.length() == 0) {
            metersTitle.setVisibility(View.GONE);
            meterContainer.setVisibility(View.GONE);
            return;
        }
        metersTitle.setVisibility(View.VISIBLE);
        meterContainer.setVisibility(View.VISIBLE);
        for (int i = 0; i < meters.length(); i++) {
            String name = meters.optString(i, "");
            if (name.isEmpty()) {
                continue;
            }
            TextView tv = new TextView(this);
            tv.setTextSize(14);
            tv.setPadding(0, UiUtil.dp(this, 2), 0, UiUtil.dp(this, 2));
            tv.setText(Tr.t(this, name) + ": \u2014");
            meterContainer.addView(tv);
            meterViews.put(name, tv);
        }
    }

    private void startMeterPolling() {
        if (meterPolling || meterViews.isEmpty()) {
            return;
        }
        meterPolling = true;
        handler.post(meterTick);
    }

    private void updateMeters(String text) {
        JSONObject effectMeters = null;
        if (text != null && !text.trim().isEmpty()) {
            try {
                JSONObject root = new JSONObject(text);
                JSONObject all = root.optJSONObject("meters");
                effectMeters = all == null ? null : all.optJSONObject(effectId);
            } catch (JSONException ignored) {
            }
        }
        for (Map.Entry<String, TextView> entry : meterViews.entrySet()) {
            String label = Tr.t(this, entry.getKey());
            TextView tv = entry.getValue();
            if (effectMeters != null && effectMeters.has(entry.getKey())) {
                double value = effectMeters.optDouble(entry.getKey(), Double.NaN);
                if (!Double.isNaN(value)) {
                    tv.setText(label + ": " + String.format(Locale.getDefault(), "%.1f", value));
                    continue;
                }
            }
            tv.setText(label + ": \u2014");
        }
    }

    // ------------------------------------------------------------------ imports

    private void onPicked(final Uri uri, final int kind) {
        if (state == null || meta == null) {
            return;
        }
        setStatus(Tr.t(this, "Loading..."));
        final Context app = getApplicationContext();
        StateIo.EXEC.execute(new Runnable() {
            @Override
            public void run() {
                String path = null;
                String err = null;
                ApoImporter.Result apoResult = null;
                try {
                    byte[] data = readUriBytes(app, uri);
                    String name = displayName(app, uri);
                    if (kind == PICK_APO) {
                        String text = new String(data, java.nio.charset.StandardCharsets.UTF_8);
                        StateRepository.storeApoFile(name, text);
                        apoResult = ApoImporter.parse(name, text, StateRepository.apoIncludeResolver());
                        if (!apoResult.success) {
                            err = "configuration could not be parsed";
                        }
                    } else if (kind == PICK_KERNEL) {
                        path = StateRepository.importKernel(name, data);
                    } else {
                        path = StateRepository.importModel(name, data);
                    }
                } catch (Exception e) {
                    err = msg(e);
                }
                final String fpath = path;
                final String ferr = err;
                final ApoImporter.Result fres = apoResult;
                StateIo.MAIN.post(new Runnable() {
                    @Override
                    public void run() {
                        if (isFinishing() || isDestroyed()) {
                            return;
                        }
                        if (fres != null) {
                            applyApo(fres);
                            return;
                        }
                        if (fpath == null) {
                            setStatus(Tr.t(EffectActivity.this, "Load failed") + ": "
                                    + (ferr == null ? "" : ferr));
                            return;
                        }
                        try {
                            if (kind == PICK_KERNEL) {
                                StateRepository.applyKernelInto(state, meta, fpath);
                            } else {
                                StateRepository.applyModelInto(state, meta, fpath);
                            }
                        } catch (Exception e) {
                            setStatus(Tr.t(EffectActivity.this, "Error") + ": " + msg(e));
                            return;
                        }
                        refreshEffectState();
                        if (paramAdapter != null) {
                            paramAdapter.rebuild();
                            paramAdapter.notifyDataSetChanged();
                        }
                        setStatus(Tr.t(EffectActivity.this, "Imported") + ": " + fpath);
                        saveNow();
                    }
                });
            }
        });
    }

    private void showPasteApoDialog() {
        final EditText input = new EditText(this);
        input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE);
        input.setMinLines(8);
        input.setHint(Tr.t(this, "Paste configuration"));
        int pad = UiUtil.dp(this, 16);
        input.setPadding(pad, pad, pad, pad);
        new MaterialAlertDialogBuilder(this)
                .setTitle(Tr.t(this, "Paste configuration"))
                .setView(input)
                .setPositiveButton(Tr.t(this, "Confirm"), (dialog, which) -> {
                    String text = input.getText() == null ? "" : input.getText().toString();
                    if (!text.trim().isEmpty()) {
                        pasteApo(text);
                    }
                })
                .setNegativeButton(Tr.t(this, "Cancel"), null)
                .show();
    }

    private void pasteApo(String text) {
        setStatus(Tr.t(this, "Loading..."));
        StateIo.EXEC.execute(new Runnable() {
            @Override
            public void run() {
                ApoImporter.Result result = null;
                String err = null;
                try {
                    StateRepository.storeApoFile("pasted.txt", text);
                    result = ApoImporter.parse("pasted.txt", text,
                            StateRepository.apoIncludeResolver());
                    if (!result.success) {
                        err = "configuration could not be parsed";
                    }
                } catch (Exception e) {
                    err = msg(e);
                }
                final ApoImporter.Result fres = result;
                final String ferr = err;
                StateIo.MAIN.post(new Runnable() {
                    @Override
                    public void run() {
                        if (isFinishing() || isDestroyed()) {
                            return;
                        }
                        if (fres == null) {
                            setStatus(Tr.t(EffectActivity.this, "Error") + ": "
                                    + (ferr == null ? "" : ferr));
                        } else {
                            applyApo(fres);
                        }
                    }
                });
            }
        });
    }

    private void applyApo(ApoImporter.Result result) {
        try {
            StateRepository.applyApoInto(state, meta, result);
        } catch (Exception e) {
            setStatus(Tr.t(this, "Error") + ": " + msg(e));
            return;
        }
        refreshEffectState();
        if (paramAdapter != null) {
            paramAdapter.rebuild();
            paramAdapter.notifyDataSetChanged();
        }
        showWarnings(result.warnings);
        saveNow();
    }

    private void showWarnings(List<String> warnings) {
        if (warnings == null || warnings.isEmpty()) {
            return;
        }
        StringBuilder sb = new StringBuilder();
        for (String w : warnings) {
            if (w != null && !w.isEmpty()) {
                if (sb.length() > 0) {
                    sb.append('\n');
                }
                sb.append(w);
            }
        }
        new MaterialAlertDialogBuilder(this)
                .setTitle(Tr.t(this, "Warnings"))
                .setMessage(sb.toString())
                .setPositiveButton(Tr.t(this, "OK"), null)
                .show();
    }

    private static byte[] readUriBytes(Context ctx, Uri uri) throws Exception {
        try (InputStream in = ctx.getContentResolver().openInputStream(uri)) {
            if (in == null) {
                throw new Exception("cannot open file");
            }
            ByteArrayOutputStream bos = new ByteArrayOutputStream();
            byte[] buf = new byte[16384];
            int n;
            long total = 0;
            while ((n = in.read(buf)) >= 0) {
                total += n;
                if (total > 64L * 1024 * 1024) {
                    throw new Exception("file too large");
                }
                bos.write(buf, 0, n);
            }
            return bos.toByteArray();
        }
    }

    private static String displayName(Context ctx, Uri uri) {
        String name = null;
        try (Cursor c = ctx.getContentResolver().query(uri, new String[]{OpenableColumns.DISPLAY_NAME},
                null, null, null)) {
            if (c != null && c.moveToFirst()) {
                name = c.getString(0);
            }
        } catch (Exception ignored) {
        }
        if (name == null || name.isEmpty()) {
            name = uri.getLastPathSegment();
        }
        if (name == null || name.isEmpty()) {
            name = "file";
        }
        return name;
    }

    private void setStatus(String text) {
        if (statusView != null) {
            statusView.setText(text == null ? "" : text);
        }
    }

    private static String msg(Throwable t) {
        return t.getMessage() != null ? t.getMessage() : t.toString();
    }

    @Override
    public void onSaved(int bytes) {
        if (isFinishing() || isDestroyed()) {
            return;
        }
        String time = new SimpleDateFormat("HH:mm:ss", Locale.getDefault()).format(new Date());
        setStatus(Tr.t(this, "Applied") + " " + time + " (" + bytes + " "
                + Tr.t(this, "bytes") + ")");
    }

    @Override
    public void onError(String message) {
        if (isFinishing() || isDestroyed()) {
            return;
        }
        setStatus(Tr.t(this, "Save failed") + ": " + message);
    }
}
