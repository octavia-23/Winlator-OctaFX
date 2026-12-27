package com.winlator.cmod.widget;

import java.util.Locale;

/** DisplayX transaction rates are distinct from the game's request rate. */
final class FrameRateText {
    private FrameRateText() {}

    // JNI sample order: native presents, synthetic presents, attempts, work ns,
    // generated frames, synthetic submissions, rejected requests, received requests.
    static String format(long elapsedNs, int mode, long[] sample) {
        if (sample == null || elapsedNs <= 0) return "-- in / -- out";
        double scale = 1e9 / elapsedNs;
        String incoming = String.format(Locale.US, "%.0f in", sample[7] * scale);
        String output = sample[0] < 0 || sample[1] < 0 ? "--"
                : String.format(Locale.US, "%.0f", (sample[0] + sample[1]) * scale);
        String rates = incoming + " / " + output + " out";
        if (mode == 0) return rates;
        String backend = mode == 1 ? "GPU" : "CPU";
        String synthetic = sample[1] < 0 ? "--" : String.format(Locale.US, "%.0f", sample[1] * scale);
        String work = sample[2] > 0
                ? String.format(Locale.US, " %.1fms", sample[3] / (1e6 * sample[2])) : "";
        long skipped = sample[6] + Math.max(0, sample[2] - sample[5]);
        return rates + " [" + backend + " " + synthetic + " FG" + work
                + (skipped > 0 ? " " + skipped + " skip" : "") + "]";
    }
}
