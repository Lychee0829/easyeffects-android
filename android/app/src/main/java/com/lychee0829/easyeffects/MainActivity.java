package com.lychee0829.easyeffects;

import android.content.Intent;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.Menu;
import android.view.MenuItem;
import android.view.View;
import android.widget.TextView;
import androidx.appcompat.app.ActionBar;
import androidx.appcompat.app.AppCompatActivity;
import androidx.recyclerview.widget.LinearLayoutManager;
import androidx.recyclerview.widget.RecyclerView;
import com.google.android.material.appbar.MaterialToolbar;
import com.google.android.material.button.MaterialButton;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * EasyEffects control app: effect chain list, enable/reorder, test tone, presets entry.
 * The DSP runs in libeasyeffects_hal.so and polls /data/local/tmp/easyeffects/state.json.
 */
public class MainActivity extends AppCompatActivity implements StateSaver.Listener {
    private static final long APPLY_DELAY_MS = 350L;

    private JSONObject meta;
    private JSONObject state;
    private EffectAdapter adapter;
    private StateSaver saver;
    private RecyclerView listView;
    private TextView statusView;
    private MaterialButton toneButton;
    private AudioTrack toneTrack;
    private boolean tonePlaying;
    private int loadGeneration;

    private final Handler handler = new Handler(Looper.getMainLooper());

    private final Runnable toneEndRunnable = new Runnable() {
        @Override
        public void run() {
            stopTone(true);
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_main);
        MaterialToolbar toolbar = findViewById(R.id.toolbar);
        setSupportActionBar(toolbar);
        toolbar.setTitle(Tr.t(this, "EasyEffects"));

        listView = findViewById(R.id.effectList);
        listView.setLayoutManager(new LinearLayoutManager(this));
        statusView = findViewById(R.id.statusView);
        toneButton = findViewById(R.id.toneButton);

        MaterialButton reloadButton = findViewById(R.id.reloadButton);
        MaterialButton allOffButton = findViewById(R.id.allOffButton);
        MaterialButton presetsButton = findViewById(R.id.presetsButton);

        reloadButton.setText(Tr.t(this, "Reload"));
        allOffButton.setText(Tr.t(this, "All off"));
        toneButton.setText(Tr.t(this, "Test tone"));
        presetsButton.setText(Tr.t(this, "Presets"));

        saver = new StateSaver(this);

        reloadButton.setOnClickListener(v -> {
            saver.flush();
            setStatus(Tr.t(this, "Loading..."));
            loadStateAsync();
        });
        allOffButton.setOnClickListener(v -> disableAll());
        toneButton.setOnClickListener(v -> {
            if (tonePlaying) {
                stopTone(true);
            } else {
                startTone();
            }
        });
        presetsButton.setOnClickListener(v ->
                startActivity(new Intent(MainActivity.this, PresetsActivity.class)));

        if (getIntent().getBooleanExtra("test_tone", false)) {
            getIntent().removeExtra("test_tone");
            handler.postDelayed(new Runnable() {
                @Override
                public void run() {
                    if (!isFinishing() && !isDestroyed() && !tonePlaying) {
                        startTone();
                    }
                }
            }, 500L);
        }
        setStatus(Tr.t(this, "Loading..."));
    }

    @Override
    protected void onResume() {
        super.onResume();
        loadStateAsync();
    }

    @Override
    protected void onPause() {
        if (saver != null) {
            saver.flush();
        }
        stopTone(false);
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        handler.removeCallbacksAndMessages(null);
        if (saver != null) {
            saver.flush();
        }
        stopTone(false);
        super.onDestroy();
    }

    @Override
    public boolean onCreateOptionsMenu(Menu menu) {
        getMenuInflater().inflate(R.menu.menu_main, menu);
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

    private void loadStateAsync() {
        final int generation = ++loadGeneration;
        final android.content.Context app = getApplicationContext();
        StateIo.EXEC.execute(new Runnable() {
            @Override
            public void run() {
                JSONObject loadedMeta = null;
                JSONObject loadedState = null;
                String err = null;
                try {
                    loadedMeta = StateRepository.metadata(app);
                } catch (Exception e) {
                    err = e.getMessage() != null ? e.getMessage() : e.toString();
                }
                if (loadedMeta != null) {
                    try {
                        loadedState = StateRepository.loadState(app);
                    } catch (Exception e) {
                        err = e.getMessage() != null ? e.getMessage() : e.toString();
                        try {
                            loadedState = StateRepository.defaultState(loadedMeta);
                        } catch (Exception ignored) {
                        }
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
                            setStatus(Tr.t(MainActivity.this, "Load failed") + ": " + (ferr == null ? "" : ferr));
                            return;
                        }
                        meta = fm;
                        state = fs;
                        adapter = new EffectAdapter(MainActivity.this, meta, state, new EffectAdapter.Listener() {
                            @Override
                            public void onStateChanged() {
                                if (state != null) {
                                    setStatus(Tr.t(MainActivity.this, "Saving..."));
                                    saver.schedule(state, APPLY_DELAY_MS);
                                }
                            }

                            @Override
                            public void onOpen(String id) {
                                Intent i = new Intent(MainActivity.this, EffectActivity.class);
                                i.putExtra(EffectActivity.EXTRA_EFFECT_ID, id);
                                startActivity(i);
                            }
                        });
                        listView.setAdapter(adapter);
                        if (ferr != null) {
                            setStatus(Tr.t(MainActivity.this, "Load failed") + ": " + ferr);
                        } else if (Tr.t(MainActivity.this, "Loading...").equals(textOf(statusView))) {
                            setStatus("");
                        }
                    }
                });
            }
        });
    }

    private static String textOf(TextView tv) {
        return tv.getText() == null ? "" : tv.getText().toString();
    }

    private void disableAll() {
        if (state == null) {
            return;
        }
        JSONObject effects = state.optJSONObject("effects");
        if (effects != null) {
            JSONArrayLike keys = new JSONArrayLike(effects);
            for (String id : keys) {
                JSONObject e = effects.optJSONObject(id);
                if (e != null) {
                    try {
                        e.put("enabled", false);
                    } catch (JSONException ignored) {
                    }
                }
            }
        }
        if (adapter != null) {
            adapter.notifyDataSetChanged();
        }
        saver.schedule(state, 0L);
        saver.flush();
    }

    /** Minimal key iterator to avoid depending on org.json's names() behaviour. */
    private static final class JSONArrayLike implements Iterable<String> {
        private final java.util.List<String> keys = new java.util.ArrayList<>();

        JSONArrayLike(JSONObject o) {
            java.util.Iterator<String> it = o.keys();
            while (it.hasNext()) {
                keys.add(it.next());
            }
        }

        @Override
        public java.util.Iterator<String> iterator() {
            return keys.iterator();
        }
    }

    private void startTone() {
        stopTone(false);
        try {
            final int rate = 48000;
            final int frames = rate * 3;
            short[] samples = new short[frames * 2];
            for (int i = 0; i < frames; i++) {
                samples[i * 2] = (short) (9000 * Math.sin(2 * Math.PI * 440.0 * i / rate));
                samples[i * 2 + 1] = (short) (9000 * Math.sin(2 * Math.PI * 660.0 * i / rate));
            }
            final AudioTrack track = new AudioTrack.Builder()
                    .setAudioAttributes(new AudioAttributes.Builder()
                            .setUsage(AudioAttributes.USAGE_MEDIA)
                            .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                            .build())
                    .setAudioFormat(new AudioFormat.Builder()
                            .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                            .setSampleRate(rate)
                            .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
                            .build())
                    .setBufferSizeInBytes(samples.length * 2)
                    .setTransferMode(AudioTrack.MODE_STATIC)
                    .build();
            track.write(samples, 0, samples.length);
            track.play();
            toneTrack = track;
            tonePlaying = true;
            toneButton.setText(Tr.t(this, "Stop"));
            setStatus(Tr.t(this, "Playing test tone"));
            handler.postDelayed(toneEndRunnable, 3400L);
        } catch (Exception e) {
            setStatus(Tr.t(this, "Error") + ": " + e.getMessage());
        }
    }

    private void stopTone(boolean updateStatus) {
        handler.removeCallbacks(toneEndRunnable);
        boolean wasPlaying = tonePlaying || toneTrack != null;
        if (toneTrack != null) {
            try {
                toneTrack.stop();
            } catch (Exception ignored) {
            }
            try {
                toneTrack.release();
            } catch (Exception ignored) {
            }
            toneTrack = null;
        }
        tonePlaying = false;
        if (toneButton != null) {
            toneButton.setText(Tr.t(this, "Test tone"));
        }
        if (updateStatus && wasPlaying) {
            setStatus(Tr.t(this, "Test tone stopped"));
        }
    }

    private void setStatus(String text) {
        if (statusView != null) {
            statusView.setText(text == null ? "" : text);
        }
    }

    @Override
    public void onSaved(int bytes) {
        if (isFinishing() || isDestroyed()) {
            return;
        }
        String time = new SimpleDateFormat("HH:mm:ss", Locale.getDefault()).format(new Date());
        setStatus(Tr.t(this, "Applied") + " " + time + " (" + bytes + " " + Tr.t(this, "bytes") + ")");
    }

    @Override
    public void onError(String message) {
        if (isFinishing() || isDestroyed()) {
            return;
        }
        setStatus(Tr.t(this, "Save failed") + ": " + message);
    }
}
