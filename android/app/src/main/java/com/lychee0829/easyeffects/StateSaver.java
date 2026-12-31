package com.lychee0829.easyeffects;

import android.os.Handler;
import java.nio.charset.StandardCharsets;
import org.json.JSONObject;

/**
 * Debounced state writer. The JSON snapshot is taken on the caller (main) thread; the actual
 * root write happens on {@link StateIo#EXEC} through StateRepository.saveState.
 */
final class StateSaver {
    interface Listener {
        void onSaved(int bytes);
        void onError(String message);
    }

    private final Handler handler = StateIo.MAIN;
    private final Listener listener;
    private final Runnable pending;
    private String snapshot;

    StateSaver(Listener listener) {
        this.listener = listener;
        this.pending = new Runnable() {
            @Override
            public void run() {
                saveSnapshot();
            }
        };
    }

    /** Schedules a save after {@code delayMs}; later calls replace the previous pending snapshot. */
    void schedule(JSONObject state, long delayMs) {
        if (state == null) {
            return;
        }
        try {
            snapshot = state.toString(2);
        } catch (org.json.JSONException e) {
            return;
        }
        handler.removeCallbacks(pending);
        handler.postDelayed(pending, Math.max(0L, delayMs));
    }

    /** Writes any pending snapshot immediately (on the shared I/O thread). Safe to call often. */
    void flush() {
        if (snapshot == null) {
            return;
        }
        handler.removeCallbacks(pending);
        saveSnapshot();
    }

    private void saveSnapshot() {
        final String text = snapshot;
        snapshot = null;
        if (text == null) {
            return;
        }
        final int bytes = text.getBytes(StandardCharsets.UTF_8).length;
        StateIo.EXEC.execute(new Runnable() {
            @Override
            public void run() {
                try {
                    StateRepository.saveState(new JSONObject(text));
                    StateIo.MAIN.post(new Runnable() {
                        @Override
                        public void run() {
                            listener.onSaved(bytes);
                        }
                    });
                } catch (final Exception e) {
                    final String msg = e.getMessage() != null ? e.getMessage() : e.toString();
                    StateIo.MAIN.post(new Runnable() {
                        @Override
                        public void run() {
                            listener.onError(msg);
                        }
                    });
                }
            }
        });
    }
}
