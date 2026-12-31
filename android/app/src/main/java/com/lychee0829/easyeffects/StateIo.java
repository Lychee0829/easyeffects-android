package com.lychee0829.easyeffects;

import android.os.Handler;
import android.os.Looper;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * One process-wide single-thread executor for state/preset I/O. Keeping all activities on the
 * same thread guarantees that a flush issued by Activity A (onPause) completes before Activity B
 * (onResume) loads the state file.
 */
final class StateIo {
    private StateIo() {}

    static final ExecutorService EXEC = Executors.newSingleThreadExecutor(r -> {
        Thread t = new Thread(r, "ee-state-io");
        t.setDaemon(true);
        return t;
    });

    static final Handler MAIN = new Handler(Looper.getMainLooper());
}
