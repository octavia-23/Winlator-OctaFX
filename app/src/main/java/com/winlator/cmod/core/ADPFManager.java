package com.winlator.cmod.core;

import android.app.Activity;
import android.app.GameManager;
import android.app.GameState;
import android.content.Context;
import android.os.Build;
import android.os.PerformanceHintManager;
import android.os.PowerManager;
import android.os.Process;
import android.os.SystemClock;
import android.system.Os;
import android.system.OsConstants;
import android.util.Log;

import java.io.File;
import java.io.FileInputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicLong;

/**
 * Closed-loop ADPF (PerformanceHintManager) controller for Wine/DXVK/VKD3D game threads.
 *
 * Replaces the legacy single-TID UI-thread hint and hard setSustainedPerformanceMode() clamp:
 * - Tracks busy game/graphics threads across /proc/<pid>/task without regex or split allocations.
 * - Uses Android 14+ Session.setThreads() in-place updates with hysteresis to avoid thrashing.
 * - Polls PowerManager.getThermalHeadroom(10) at most every 10s (per Android API guidance).
 * - Separates default SUSTAINED mode (smooth thermal headroom ramp-down + steady hold ratio)
 *   from optional PEAK_COOLED mode (monitor-only headroom, aggressive clock target for active cooling).
 * - Works on both Adreno and Mali with zero chipset allowlists.
 */
public final class ADPFManager {
    private static final String TAG = "ADPFManager";

    public enum Mode {
        SUSTAINED,
        PEAK_COOLED
    }

    private static final long DEFAULT_TARGET_NS = 16_666_666L;
    private static final long MIN_REPORT_INTERVAL_MS = 100L;
    private static final long MAX_REPORT_INTERVAL_MS = 500L;
    private static final long SCAN_INTERVAL_MS = 1_500L;
    private static final long HEADROOM_POLL_MS = 10_000L;
    private static final long PAUSED_SLEEP_MS = 250L;
    private static final int MAX_THREADS = 8;
    private static final int MAX_IDLE_SCANS = 8;
    private static final int PACE_WINDOW_SAMPLES = 6;
    private static final double PACE_TOLERANCE = 0.06;
    private static final double HOLD_BUDGET_RATIO = 0.94;
    private static final double BOOST_GAIN_DEFAULT = 1.15;
    private static final double BOOST_GAIN_MIN = 1.08;
    private static final double BOOST_GAIN_MAX = 1.38;
    private static final float HEADROOM_RAMP_START = 0.65f;
    private static final float HEADROOM_CUTOFF = 0.92f;
    private static final double ENTER_THRESHOLD = 0.14;
    private static final double LEAVE_THRESHOLD = 0.08;
    private static final double GRAPHICS_BONUS = 0.10;
    private static final int PEAK_MIN_GOAL_FPS = 120;

    private static final String[] GRAPHICS_THREAD_PREFIXES = {
        "dxvk", "vkd3d", "vulkan", "render", "displayx", "egl", "mesa", "gallium", "wine_d3d"
    };

    private static final String[] IGNORED_PROCESS_PREFIXES = {
        "wineserver", "services", "plugplay", "explorer", "svchost", "rpcss", "tabtip", "steamwebhelper"
    };

    private final AtomicLong frameCount = new AtomicLong(0);
    private final AtomicBoolean paused = new AtomicBoolean(false);
    private volatile boolean running = false;
    private volatile Mode mode = Mode.SUSTAINED;
    private volatile float targetRefreshRate = 60.0f;
    private volatile float latestThermalHeadroom = Float.NaN;
    private Thread worker = null;

    /**
     * Kept for legacy callers; modern Android prefers closed-loop ADPF over
     * Window.setSustainedPerformanceMode() because the window flag permanently
     * caps CPU/GPU clocks low on many OEM ROMs even under active cooling.
     */
    public static void setSustainedPerformanceMode(Activity activity, boolean enabled) {
        if (activity == null) return;
        try {
            PowerManager pm = (PowerManager) activity.getSystemService(Context.POWER_SERVICE);
            if (pm != null && pm.isSustainedPerformanceModeSupported()) {
                activity.getWindow().setSustainedPerformanceMode(enabled);
                Log.i(TAG, "Legacy sustained performance window mode set to: " + enabled);
            }
        } catch (Throwable t) {
            Log.w(TAG, "Failed setting sustained performance mode: " + t.getMessage());
        }
    }

    /**
     * Signals Android 13+ GameManager that active gameplay is running/paused so OEM
     * thermal and scheduler daemons cooperate properly on both Snapdragon and MediaTek.
     */
    public static void setGameStatePlaying(Activity activity, boolean playing) {
        if (activity == null || Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU) return;
        try {
            GameManager gm = activity.getSystemService(GameManager.class);
            if (gm != null) {
                int state = playing
                        ? GameState.MODE_GAMEPLAY_UNINTERRUPTIBLE
                        : GameState.MODE_CONTENT;
                gm.setGameState(new GameState(false, state));
            }
        } catch (Throwable t) {
            Log.w(TAG, "Failed setting GameState: " + t.getMessage());
        }
    }

    public void init(Context context, float refreshRate) {
        init(context, refreshRate, Mode.SUSTAINED);
    }

    public synchronized void init(Context context, float refreshRate, Mode profileMode) {
        if (context == null) return;
        this.mode = profileMode != null ? profileMode : Mode.SUSTAINED;
        this.targetRefreshRate = refreshRate > 20.0f ? refreshRate : 60.0f;
        if (running) return;
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) {
            Log.i(TAG, "ADPF skipped: requires Android 12+ (API " + Build.VERSION.SDK_INT + ")");
            return;
        }
        final Context appContext = context.getApplicationContext();
        final PerformanceHintManager hintManager = appContext.getSystemService(PerformanceHintManager.class);
        final PowerManager powerManager = appContext.getSystemService(PowerManager.class);
        if (hintManager == null || powerManager == null) {
            Log.w(TAG, "ADPF unavailable: missing PerformanceHintManager or PowerManager");
            return;
        }
        running = true;
        paused.set(false);
        worker = new Thread(() -> loop(hintManager, powerManager), "octafx-adpf-boost");
        worker.setDaemon(true);
        worker.start();
        Log.i(TAG, "ADPF loop started (mode=" + this.mode + ", hz=" + this.targetRefreshRate + ")");
    }

    public void onFrame() {
        frameCount.incrementAndGet();
    }

    public void pause() {
        paused.set(true);
    }

    public void resume() {
        paused.set(false);
    }

    public float getLatestThermalHeadroom() {
        return latestThermalHeadroom;
    }

    public boolean isThermalWarning() {
        float hr = latestThermalHeadroom;
        return !Float.isNaN(hr) && hr >= HEADROOM_CUTOFF;
    }

    public synchronized void close() {
        if (running) Log.i(TAG, "ADPF loop stopped.");
        running = false;
        paused.set(false);
        if (worker != null) {
            worker.interrupt();
            worker = null;
        }
        latestThermalHeadroom = Float.NaN;
    }

    private void loop(PerformanceHintManager hintManager, PowerManager powerManager) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) return;

        long reportIntervalMs = computeReportIntervalMs(hintManager);
        int scanIntervalTicks = (int) Math.max(1L, SCAN_INTERVAL_MS / reportIntervalMs);
        ThreadLoadSampler sampler = new ThreadLoadSampler(Process.myPid(), Process.myUid());

        PerformanceHintManager.Session session = null;
        long currentTargetNs = DEFAULT_TARGET_NS;
        int[] activeTids = new int[0];
        Set<Integer> activeTidSet = new HashSet<>();
        ArrayDeque<FrameSample> frameSamples = new ArrayDeque<>(PACE_WINDOW_SAMPLES + 2);

        long lastHeadroomCheckMs = 0L;
        long lastSeenFrames = -1L;
        int idleNoFramesScans = 0;
        int consecutiveFailures = 0;
        long reportDurationNs = Math.round(currentTargetNs * BOOST_GAIN_DEFAULT);
        int tick = 0;

        try {
            while (running && !Thread.currentThread().isInterrupted()) {
                if (paused.get()) {
                    closeQuietly(session);
                    session = null;
                    activeTids = new int[0];
                    activeTidSet.clear();
                    idleNoFramesScans = 0;
                    Thread.sleep(PAUSED_SLEEP_MS);
                    continue;
                }

                if (tick++ % scanIntervalTicks == 0) {
                    long nowMs = SystemClock.elapsedRealtime();
                    if (lastHeadroomCheckMs == 0L || nowMs - lastHeadroomCheckMs >= HEADROOM_POLL_MS) {
                        lastHeadroomCheckMs = nowMs;
                        latestThermalHeadroom = readThermalHeadroom(powerManager);
                    }

                    long currentFrames = frameCount.get();
                    frameSamples.addLast(new FrameSample(nowMs, currentFrames));
                    while (frameSamples.size() > PACE_WINDOW_SAMPLES) frameSamples.removeFirst();

                    if (lastSeenFrames == currentFrames) {
                        idleNoFramesScans++;
                    } else {
                        idleNoFramesScans = 0;
                        lastSeenFrames = currentFrames;
                    }

                    boolean peakMode = mode == Mode.PEAK_COOLED;
                    int thermalStatus = powerManager.getCurrentThermalStatus();
                    boolean severeThermal = thermalStatus >= PowerManager.THERMAL_STATUS_SEVERE;
                    float headroom = latestThermalHeadroom;

                    // In SUSTAINED mode, back off cleanly if idle or thermally critical.
                    // In PEAK_COOLED mode, monitor headroom without hard-shutting down the session.
                    boolean thermalStop = !peakMode && (severeThermal || (!Float.isNaN(headroom) && headroom >= HEADROOM_CUTOFF));
                    if (idleNoFramesScans >= MAX_IDLE_SCANS || thermalStop) {
                        if (session != null) {
                            closeQuietly(session);
                            session = null;
                            activeTids = new int[0];
                            activeTidSet.clear();
                        }
                        Thread.sleep(reportIntervalMs);
                        continue;
                    }

                    double goalFps = peakMode
                            ? Math.max(targetRefreshRate, PEAK_MIN_GOAL_FPS)
                            : targetRefreshRate;
                    long desiredTargetNs = Math.max(1L, Math.round(1_000_000_000.0 / goalFps));
                    double measuredFps = computeMeasuredFps(frameSamples);
                    boolean holdingPace = !peakMode && isHoldingPace(measuredFps, goalFps);
                    reportDurationNs = computeReportWorkNs(
                            desiredTargetNs,
                            measuredFps,
                            goalFps,
                            holdingPace,
                            peakMode ? Float.NaN : headroom
                    );

                    Map<Integer, ThreadLoad> loads = sampler.sample();
                    int[] nextTids = selectThreads(activeTidSet, loads);
                    if (nextTids.length == 0) {
                        if (session != null) {
                            closeQuietly(session);
                            session = null;
                            activeTids = new int[0];
                            activeTidSet.clear();
                        }
                    } else if (session == null) {
                        try {
                            session = hintManager.createHintSession(nextTids, desiredTargetNs);
                            if (session != null) {
                                currentTargetNs = desiredTargetNs;
                                activeTids = nextTids;
                                activeTidSet.clear();
                                for (int tid : nextTids) activeTidSet.add(tid);
                                consecutiveFailures = 0;
                            }
                        } catch (Throwable t) {
                            consecutiveFailures++;
                            Log.w(TAG, "createHintSession failed (" + consecutiveFailures + "): " + t.getMessage());
                            if (consecutiveFailures >= 5) return;
                        }
                    } else {
                        if (desiredTargetNs != currentTargetNs) {
                            try {
                                session.updateTargetWorkDuration(desiredTargetNs);
                                currentTargetNs = desiredTargetNs;
                            } catch (Throwable ignored) {}
                        }
                        if (!sameSet(activeTids, nextTids)) {
                            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
                                try {
                                    session.setThreads(nextTids);
                                    activeTids = nextTids;
                                    activeTidSet.clear();
                                    for (int tid : nextTids) activeTidSet.add(tid);
                                } catch (Throwable t) {
                                    closeQuietly(session);
                                    session = null;
                                    activeTids = new int[0];
                                    activeTidSet.clear();
                                }
                            } else {
                                closeQuietly(session);
                                session = null;
                                activeTids = new int[0];
                                activeTidSet.clear();
                            }
                        }
                    }
                }

                if (session != null && reportDurationNs > 0L) {
                    try {
                        session.reportActualWorkDuration(reportDurationNs);
                    } catch (Throwable t) {
                        closeQuietly(session);
                        session = null;
                        activeTids = new int[0];
                        activeTidSet.clear();
                    }
                }

                Thread.sleep(reportIntervalMs);
            }
        } catch (InterruptedException ignored) {
            Thread.currentThread().interrupt();
        } finally {
            closeQuietly(session);
        }
    }

    private static long computeReportIntervalMs(PerformanceHintManager hintManager) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) return 200L;
        try {
            long preferredMs = hintManager.getPreferredUpdateRateNanos() / 1_000_000L;
            if (preferredMs > 0L) {
                return Math.max(MIN_REPORT_INTERVAL_MS, Math.min(MAX_REPORT_INTERVAL_MS, preferredMs));
            }
        } catch (Throwable ignored) {}
        return 200L;
    }

    private static float readThermalHeadroom(PowerManager pm) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) return Float.NaN;
        try {
            float hr = pm.getThermalHeadroom(10);
            return Float.isFinite(hr) ? hr : Float.NaN;
        } catch (Throwable ignored) {
            return Float.NaN;
        }
    }

    private static double computeMeasuredFps(ArrayDeque<FrameSample> samples) {
        if (samples.size() < 2) return 0.0;
        FrameSample first = samples.peekFirst();
        FrameSample last = samples.peekLast();
        if (first == null || last == null) return 0.0;
        long dtMs = last.timeMs - first.timeMs;
        long df = last.frames - first.frames;
        if (dtMs <= 0L || df <= 0L) return 0.0;
        return (df * 1000.0) / dtMs;
    }

    private static boolean isHoldingPace(double measuredFps, double goalFps) {
        if (measuredFps <= 1.0 || goalFps <= 1.0) return false;
        if (Math.abs(measuredFps - goalFps) <= goalFps * PACE_TOLERANCE) return true;
        double halfRate = goalFps * 0.5;
        return halfRate >= 50.0 && Math.abs(measuredFps - halfRate) <= halfRate * PACE_TOLERANCE;
    }

    private static long computeReportWorkNs(
            long targetNs,
            double measuredFps,
            double goalFps,
            boolean holdingPace,
            float thermalHeadroom
    ) {
        if (holdingPace) {
            return Math.max(1L, Math.round(targetNs * HOLD_BUDGET_RATIO));
        }
        double deficit = (measuredFps > 1.0 && goalFps > 1.0)
                ? Math.max(0.0, Math.min(1.0, (goalFps - measuredFps) / goalFps))
                : 0.5;
        double gain = BOOST_GAIN_MIN + deficit * (BOOST_GAIN_MAX - BOOST_GAIN_MIN);
        if (!Float.isNaN(thermalHeadroom) && thermalHeadroom > HEADROOM_RAMP_START) {
            double t = Math.max(0.0, Math.min(1.0,
                    (thermalHeadroom - HEADROOM_RAMP_START) / (HEADROOM_CUTOFF - HEADROOM_RAMP_START)));
            gain = gain - (gain - 1.05) * t;
        }
        return Math.max(1L, Math.round(targetNs * gain));
    }

    private static int[] selectThreads(Set<Integer> currentBoosted, Map<Integer, ThreadLoad> loads) {
        if (loads.isEmpty()) return new int[0];
        List<ThreadLoad> eligible = new ArrayList<>(loads.size());
        for (ThreadLoad load : loads.values()) {
            double threshold = currentBoosted.contains(load.tid) ? LEAVE_THRESHOLD : ENTER_THRESHOLD;
            if (load.score >= threshold) eligible.add(load);
        }
        if (eligible.isEmpty()) return new int[0];
        eligible.sort(Comparator
                .comparing((ThreadLoad l) -> !currentBoosted.contains(l.tid))
                .thenComparing((ThreadLoad l) -> -l.score));
        int count = Math.min(MAX_THREADS, eligible.size());
        int[] out = new int[count];
        for (int i = 0; i < count; i++) out[i] = eligible.get(i).tid;
        return out;
    }

    private static boolean sameSet(int[] a, int[] b) {
        if (a.length != b.length) return false;
        Set<Integer> s = new HashSet<>(a.length * 2);
        for (int v : a) s.add(v);
        for (int v : b) if (!s.contains(v)) return false;
        return true;
    }

    private static void closeQuietly(PerformanceHintManager.Session session) {
        if (session == null || Build.VERSION.SDK_INT < Build.VERSION_CODES.S) return;
        try {
            session.close();
        } catch (Throwable ignored) {}
    }

    private static final class FrameSample {
        final long timeMs;
        final long frames;
        FrameSample(long timeMs, long frames) {
            this.timeMs = timeMs;
            this.frames = frames;
        }
    }

    private static final class ThreadLoad {
        final int tid;
        final double score;
        ThreadLoad(int tid, double score) {
            this.tid = tid;
            this.score = score;
        }
    }

    private static final class ThreadLoadSampler {
        private final int selfPid;
        private final int selfUid;
        private final long hz;
        private final Map<Integer, Long> prevTicks = new HashMap<>();
        private long prevSampleMs = 0L;
        private final byte[] buf = new byte[512];

        ThreadLoadSampler(int selfPid, int selfUid) {
            this.selfPid = selfPid;
            this.selfUid = selfUid;
            long clk = 100L;
            try {
                clk = Os.sysconf(OsConstants._SC_CLK_TCK);
                if (clk <= 0L) clk = 100L;
            } catch (Throwable ignored) {}
            this.hz = clk;
        }

        Map<Integer, ThreadLoad> sample() {
            long nowMs = SystemClock.elapsedRealtime();
            double elapsedSec = prevSampleMs > 0L ? (nowMs - prevSampleMs) / 1000.0 : 0.0;
            prevSampleMs = nowMs;

            Map<Integer, Long> nextTicks = new HashMap<>();
            Map<Integer, ThreadLoad> loads = new HashMap<>();
            File procDir = new File("/proc");
            File[] entries = procDir.listFiles();
            if (entries == null) {
                sampleProcessTasks(new File("/proc/" + selfPid), elapsedSec, nextTicks, loads);
            } else {
                for (File proc : entries) {
                    int pid = parsePositiveInt(proc.getName());
                    if (pid <= 0) continue;
                    if (pid != selfPid) {
                        try {
                            if (Os.stat(proc.getPath()).st_uid != selfUid) continue;
                        } catch (Throwable ignored) {
                            continue;
                        }
                        String procComm = readSmall(new File(proc, "comm"));
                        if (isIgnoredProcess(procComm)) continue;
                    }
                    sampleProcessTasks(proc, elapsedSec, nextTicks, loads);
                }
            }
            prevTicks.clear();
            prevTicks.putAll(nextTicks);
            return loads;
        }

        private void sampleProcessTasks(
                File procDir,
                double elapsedSec,
                Map<Integer, Long> nextTicks,
                Map<Integer, ThreadLoad> loads
        ) {
            File taskDir = new File(procDir, "task");
            File[] tasks = taskDir.listFiles();
            if (tasks == null) return;
            for (File t : tasks) {
                int tid = parsePositiveInt(t.getName());
                if (tid <= 0) continue;
                String comm = readSmall(new File(t, "comm"));
                if (isIgnoredProcess(comm)) continue;
                long ticks = readStatCpuTicks(new File(t, "stat"));
                if (ticks < 0L) continue;
                nextTicks.put(tid, ticks);
                Long prev = prevTicks.get(tid);
                if (prev != null && elapsedSec > 0.1 && ticks >= prev) {
                    double share = ((ticks - prev) / (double) hz) / elapsedSec;
                    double bonus = isGraphicsThread(comm) ? GRAPHICS_BONUS : 0.0;
                    loads.put(tid, new ThreadLoad(tid, share + bonus));
                }
            }
        }

        private String readSmall(File f) {
            try (FileInputStream in = new FileInputStream(f)) {
                int n = in.read(buf, 0, Math.min(buf.length, 64));
                if (n <= 0) return "";
                return new String(buf, 0, n, StandardCharsets.UTF_8).trim().toLowerCase(Locale.ROOT);
            } catch (Throwable ignored) {
                return "";
            }
        }

        private long readStatCpuTicks(File f) {
            try (FileInputStream in = new FileInputStream(f)) {
                int n = in.read(buf, 0, buf.length);
                if (n <= 0) return -1L;
                int rparen = -1;
                for (int i = n - 1; i >= 0; i--) {
                    if (buf[i] == ')') {
                        rparen = i;
                        break;
                    }
                }
                if (rparen < 0 || rparen + 2 >= n) return -1L;
                int idx = rparen + 2;
                int field = 0;
                long utime = -1L;
                long stime = -1L;
                while (idx < n && field <= 12) {
                    while (idx < n && buf[idx] == ' ') idx++;
                    int start = idx;
                    while (idx < n && buf[idx] != ' ' && buf[idx] != '\n') idx++;
                    if (field == 11) utime = parseLongBytes(buf, start, idx);
                    else if (field == 12) {
                        stime = parseLongBytes(buf, start, idx);
                        break;
                    }
                    field++;
                }
                return (utime >= 0L && stime >= 0L) ? utime + stime : -1L;
            } catch (Throwable ignored) {
                return -1L;
            }
        }

        private static boolean isIgnoredProcess(String commLower) {
            if (commLower.isEmpty()) return false;
            for (String p : IGNORED_PROCESS_PREFIXES) {
                if (commLower.startsWith(p)) return true;
            }
            return false;
        }

        private static boolean isGraphicsThread(String commLower) {
            for (String p : GRAPHICS_THREAD_PREFIXES) {
                if (commLower.startsWith(p)) return true;
            }
            return false;
        }

        private static int parsePositiveInt(String s) {
            if (s.isEmpty() || s.length() > 9) return -1;
            int val = 0;
            for (int i = 0; i < s.length(); i++) {
                char c = s.charAt(i);
                if (c < '0' || c > '9') return -1;
                val = val * 10 + (c - '0');
            }
            return val;
        }

        private static long parseLongBytes(byte[] b, int start, int end) {
            if (start >= end) return -1L;
            long val = 0L;
            for (int i = start; i < end; i++) {
                int c = b[i];
                if (c < '0' || c > '9') return -1L;
                val = val * 10L + (c - '0');
            }
            return val;
        }
    }
}
