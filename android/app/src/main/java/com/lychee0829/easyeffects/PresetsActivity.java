package com.lychee0829.easyeffects;

import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.text.InputType;
import android.view.LayoutInflater;
import android.view.Menu;
import android.view.MenuItem;
import android.view.View;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;
import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.appcompat.app.AppCompatActivity;
import com.google.android.material.appbar.MaterialToolbar;
import com.google.android.material.button.MaterialButton;
import com.google.android.material.dialog.MaterialAlertDialogBuilder;
import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.List;
import org.json.JSONObject;

/**
 * Preset management: import upstream EasyEffects presets (file or pasted JSON), save the
 * current state as a local preset, and load/delete stored presets.
 */
public class PresetsActivity extends AppCompatActivity {
    private JSONObject meta;
    private JSONObject state;
    private LinearLayout presetContainer;
    private TextView statusView;
    private int refreshGeneration;

    private final ActivityResultLauncher<String[]> picker = registerForActivityResult(
            new ActivityResultContracts.OpenDocument(), uri -> {
                if (uri != null) {
                    importPresetFile(uri);
                }
            });

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_presets);
        MaterialToolbar toolbar = findViewById(R.id.toolbar);
        setSupportActionBar(toolbar);
        if (getSupportActionBar() != null) {
            getSupportActionBar().setTitle(Tr.t(this, "Presets"));
            getSupportActionBar().setDisplayHomeAsUpEnabled(true);
        }

        presetContainer = findViewById(R.id.presetContainer);
        statusView = findViewById(R.id.statusView);
        MaterialButton importButton = findViewById(R.id.importUpstreamButton);
        MaterialButton pasteButton = findViewById(R.id.pastePresetButton);
        MaterialButton saveButton = findViewById(R.id.savePresetButton);
        importButton.setText(Tr.t(this, "Import upstream preset"));
        pasteButton.setText(Tr.t(this, "Paste"));
        saveButton.setText(Tr.t(this, "Save preset"));

        importButton.setOnClickListener(v ->
                picker.launch(new String[]{"application/json", "text/plain", "*/*"}));
        pasteButton.setOnClickListener(v -> showPasteDialog());
        saveButton.setOnClickListener(v -> showSaveDialog());
    }

    @Override
    protected void onResume() {
        super.onResume();
        refreshList();
    }

    @Override
    public boolean onSupportNavigateUp() {
        finish();
        return true;
    }

    @Override
    public boolean onCreateOptionsMenu(Menu menu) {
        getMenuInflater().inflate(R.menu.menu_presets, menu);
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

    // ------------------------------------------------------------------ preset list

    private void refreshList() {
        final int generation = ++refreshGeneration;
        final List<String[]> rows = new ArrayList<>();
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
                    List<String> names = StateRepository.listPresets();
                    for (String name : names) {
                        boolean upstream = false;
                        try {
                            upstream = StateRepository.isUpstreamPreset(
                                    new JSONObject(StateRepository.readPreset(name)));
                        } catch (Exception ignored) {
                        }
                        rows.add(new String[]{name, upstream ? "1" : "0"});
                    }
                } catch (Exception e) {
                    err = msg(e);
                }
                final JSONObject fm = loadedMeta;
                final JSONObject fs = loadedState;
                final String ferr = err;
                StateIo.MAIN.post(new Runnable() {
                    @Override
                    public void run() {
                        if (isFinishing() || isDestroyed() || generation != refreshGeneration) {
                            return;
                        }
                        if (fm != null) {
                            meta = fm;
                        }
                        if (fs != null) {
                            state = fs;
                        }
                        renderRows(rows);
                        if (ferr != null) {
                            setStatus(Tr.t(PresetsActivity.this, "Load failed") + ": " + ferr);
                        }
                    }
                });
            }
        });
    }

    private void renderRows(List<String[]> rows) {
        presetContainer.removeAllViews();
        if (rows.isEmpty()) {
            TextView tv = new TextView(this);
            tv.setText(Tr.t(this, "No presets"));
            tv.setPadding(UiUtil.dp(this, 8), UiUtil.dp(this, 12),
                    UiUtil.dp(this, 8), UiUtil.dp(this, 12));
            presetContainer.addView(tv);
            return;
        }
        LayoutInflater inflater = LayoutInflater.from(this);
        for (final String[] row : rows) {
            final String fileName = row[0];
            boolean upstream = "1".equals(row[1]);
            View view = inflater.inflate(R.layout.item_preset, presetContainer, false);
            TextView nameView = view.findViewById(R.id.presetName);
            TextView typeView = view.findViewById(R.id.presetType);
            MaterialButton loadButton = view.findViewById(R.id.loadPresetButton);
            MaterialButton deleteButton = view.findViewById(R.id.deletePresetButton);
            String display = fileName.endsWith(".json")
                    ? fileName.substring(0, fileName.length() - 5) : fileName;
            nameView.setText(display);
            typeView.setText(Tr.t(this, upstream ? "Upstream preset" : "Native preset"));
            loadButton.setText(Tr.t(this, "Load"));
            deleteButton.setText(Tr.t(this, "Delete"));
            loadButton.setOnClickListener(v -> loadPreset(fileName));
            deleteButton.setOnClickListener(v -> confirmDelete(fileName, display));
            presetContainer.addView(view);
        }
    }

    private void loadPreset(final String fileName) {
        setStatus(Tr.t(this, "Loading..."));
        final Context app = getApplicationContext();
        StateIo.EXEC.execute(new Runnable() {
            @Override
            public void run() {
                String error = null;
                final List<String> warnings = new ArrayList<>();
                try {
                    JSONObject currentMeta = StateRepository.metadata(app);
                    JSONObject current = StateRepository.loadState(app);
                    String text = StateRepository.readPreset(fileName);
                    JSONObject next = StateRepository.parsePresetFile(text, currentMeta, current,
                            warnings);
                    StateRepository.saveState(next);
                    try {
                        if (StateRepository.isUpstreamPreset(new JSONObject(text))) {
                            StateRepository.storeUpstreamPreset(
                                    "pasted-" + System.currentTimeMillis(), text);
                        }
                    } catch (Exception ignored) {
                    }
                } catch (Exception e) {
                    error = msg(e);
                }
                final String ferr = error;
                StateIo.MAIN.post(new Runnable() {
                    @Override
                    public void run() {
                        if (isFinishing() || isDestroyed()) {
                            return;
                        }
                        if (ferr != null) {
                            setStatus(Tr.t(PresetsActivity.this, "Load failed") + ": " + ferr);
                        } else {
                            setStatus(Tr.t(PresetsActivity.this, "Preset loaded"));
                            showWarnings(warnings);
                        }
                    }
                });
            }
        });
    }

    private void confirmDelete(final String fileName, String display) {
        new MaterialAlertDialogBuilder(this)
                .setTitle(Tr.t(this, "Delete this preset?"))
                .setMessage(display)
                .setPositiveButton(Tr.t(this, "Confirm"), (dialog, which) -> deletePreset(fileName))
                .setNegativeButton(Tr.t(this, "Cancel"), null)
                .show();
    }

    private void deletePreset(final String fileName) {
        StateIo.EXEC.execute(new Runnable() {
            @Override
            public void run() {
                String error = null;
                try {
                    StateRepository.deletePreset(fileName);
                } catch (Exception e) {
                    error = msg(e);
                }
                final String ferr = error;
                StateIo.MAIN.post(new Runnable() {
                    @Override
                    public void run() {
                        if (isFinishing() || isDestroyed()) {
                            return;
                        }
                        if (ferr != null) {
                            setStatus(Tr.t(PresetsActivity.this, "Delete failed") + ": " + ferr);
                        } else {
                            setStatus(Tr.t(PresetsActivity.this, "Preset deleted"));
                            refreshList();
                        }
                    }
                });
            }
        });
    }

    // ------------------------------------------------------------------ save current state

    private void showSaveDialog() {
        final EditText input = new EditText(this);
        input.setInputType(InputType.TYPE_CLASS_TEXT);
        input.setHint(Tr.t(this, "Enter a preset name"));
        int pad = UiUtil.dp(this, 16);
        input.setPadding(pad, pad, pad, pad);
        new MaterialAlertDialogBuilder(this)
                .setTitle(Tr.t(this, "Save preset"))
                .setView(input)
                .setPositiveButton(Tr.t(this, "Confirm"), (dialog, which) -> {
                    String name = input.getText() == null ? "" : input.getText().toString().trim();
                    if (!name.isEmpty()) {
                        savePreset(name);
                    }
                })
                .setNegativeButton(Tr.t(this, "Cancel"), null)
                .show();
    }

    private void savePreset(final String name) {
        setStatus(Tr.t(this, "Saving..."));
        final Context app = getApplicationContext();
        StateIo.EXEC.execute(new Runnable() {
            @Override
            public void run() {
                String error = null;
                try {
                    JSONObject current = StateRepository.loadState(app);
                    StateRepository.savePreset(name, current.toString(2));
                } catch (Exception e) {
                    error = msg(e);
                }
                final String ferr = error;
                StateIo.MAIN.post(new Runnable() {
                    @Override
                    public void run() {
                        if (isFinishing() || isDestroyed()) {
                            return;
                        }
                        if (ferr != null) {
                            setStatus(Tr.t(PresetsActivity.this, "Save failed") + ": " + ferr);
                        } else {
                            setStatus(Tr.t(PresetsActivity.this, "Preset saved"));
                            refreshList();
                        }
                    }
                });
            }
        });
    }

    // ------------------------------------------------------------------ import / paste

    private void showPasteDialog() {
        final EditText input = new EditText(this);
        input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE);
        input.setMinLines(8);
        input.setHint(Tr.t(this, "Paste preset JSON"));
        int pad = UiUtil.dp(this, 16);
        input.setPadding(pad, pad, pad, pad);
        new MaterialAlertDialogBuilder(this)
                .setTitle(Tr.t(this, "Paste preset JSON"))
                .setView(input)
                .setPositiveButton(Tr.t(this, "Confirm"), (dialog, which) -> {
                    String text = input.getText() == null ? "" : input.getText().toString();
                    if (!text.trim().isEmpty()) {
                        applyPastedPreset(text);
                    }
                })
                .setNegativeButton(Tr.t(this, "Cancel"), null)
                .show();
    }

    private void applyPastedPreset(final String text) {
        setStatus(Tr.t(this, "Loading..."));
        final Context app = getApplicationContext();
        StateIo.EXEC.execute(new Runnable() {
            @Override
            public void run() {
                String error = null;
                final List<String> warnings = new ArrayList<>();
                try {
                    JSONObject currentMeta = StateRepository.metadata(app);
                    JSONObject current = StateRepository.loadState(app);
                    JSONObject next = StateRepository.parsePresetFile(text, currentMeta, current,
                            warnings);
                    StateRepository.saveState(next);
                    try {
                        if (StateRepository.isUpstreamPreset(new JSONObject(text))) {
                            StateRepository.storeUpstreamPreset(
                                    "pasted-" + System.currentTimeMillis(), text);
                        }
                    } catch (Exception ignored) {
                    }
                } catch (Exception e) {
                    error = msg(e);
                }
                final String ferr = error;
                StateIo.MAIN.post(new Runnable() {
                    @Override
                    public void run() {
                        if (isFinishing() || isDestroyed()) {
                            return;
                        }
                        if (ferr != null) {
                            setStatus(Tr.t(PresetsActivity.this, "Load failed") + ": " + ferr);
                        } else {
                            setStatus(Tr.t(PresetsActivity.this, "Imported"));
                            showWarnings(warnings);
                            refreshList();
                        }
                    }
                });
            }
        });
    }

    private void importPresetFile(final Uri uri) {
        setStatus(Tr.t(this, "Loading..."));
        final Context app = getApplicationContext();
        StateIo.EXEC.execute(new Runnable() {
            @Override
            public void run() {
                String error = null;
                final List<String> warnings = new ArrayList<>();
                try {
                    String text = new String(readUriBytes(app, uri),
                            java.nio.charset.StandardCharsets.UTF_8);
                    String name = displayName(app, uri);
                    JSONObject currentMeta = StateRepository.metadata(app);
                    JSONObject current = StateRepository.loadState(app);
                    JSONObject next = StateRepository.parsePresetFile(text, currentMeta, current,
                            warnings);
                    StateRepository.saveState(next);
                    StateRepository.storeUpstreamPreset(name, text);
                } catch (Exception e) {
                    error = msg(e);
                }
                final String ferr = error;
                StateIo.MAIN.post(new Runnable() {
                    @Override
                    public void run() {
                        if (isFinishing() || isDestroyed()) {
                            return;
                        }
                        if (ferr != null) {
                            setStatus(Tr.t(PresetsActivity.this, "Import failed") + ": " + ferr);
                        } else {
                            setStatus(Tr.t(PresetsActivity.this, "Imported"));
                            showWarnings(warnings);
                            refreshList();
                        }
                    }
                });
            }
        });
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
            while ((n = in.read(buf)) >= 0) {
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
            name = "preset.json";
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
}
