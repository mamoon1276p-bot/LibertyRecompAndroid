package com.libertyrecomp;

import java.util.List;

/** Launch-only switches; never writes game settings, saves, or driver files. */
final class OnyxEngineOptions {
    static final String KEY = "onyx_ultimate_options";
    static final int FAST = 1, AHEAD = 2, PIN = 4, CACHE = 8, STREAM = 16, DETAIL = 32, MANUAL = 64;
    static final int AUTO = 128, DISPLAY = 256;
    static final int DEFAULT = FAST | AUTO | DISPLAY | STREAM;
    static int defaultsFor(String device) {
        return "onyx".equals(device) ? DEFAULT : FAST;
    }
    static final int[] FLAGS = {AUTO, DISPLAY, FAST, AHEAD, PIN, CACHE, STREAM, DETAIL, MANUAL};
    static final String[] LABELS = {
        "Onyx frame pacing and early pipeline preparation",
        "Start with 1080p preset and a 60 FPS cap (off uses saved display settings)",
        "Optimized recorder (recommended)",
        "One extra frame in flight (may add input latency)",
        "Fast-core affinity (experimental; V2 did not prove a speedup)",
        "Longer texture cache if GPU budget permits (more memory)",
        "Pause extra city prefetch at 128 pending requests",
        "Sparse detailed diagnostics during capture only",
        "Use manual engine arguments instead of switches"
    };

    static boolean enabled(int mask, int flag) { return (mask & flag) != 0; }
    static void set(List<String> args, String name, Object value) {
        String prefix = "--" + name + "=";
        args.removeIf(a -> a.startsWith(prefix));
        args.add(prefix + value);
    }

    static boolean automatic(int mask, boolean safe) {
        return !safe && !enabled(mask, MANUAL) && enabled(mask, AUTO);
    }

    static boolean safeMode(List<String> args) {
        return args.stream().anyMatch(s -> s.equals("--gta4_safe_mode") ||
                s.equalsIgnoreCase("--gta4_safe_mode=true") || s.equals("--gta4_safe_mode=1"));
    }

    private static boolean has(List<String> args, String name) {
        String key = "--" + name + "=";
        return args.stream().anyMatch(s -> s.startsWith(key));
    }

    static void apply(List<String> args, int mask, boolean safe) {
        if (enabled(mask, MANUAL) && !safe) return;
        if (!safe && enabled(mask, DISPLAY)) {
            // The launch preset yields to explicit engine arguments. No file writes.
            if (!has(args, "resolution") && !has(args, "video_mode_width")
                    && !has(args, "video_mode_height")) args.add("--resolution=1080p");
            if (!has(args, "gta4_frame_limit")) args.add("--gta4_frame_limit=60");
        }
        set(args, "onyx_pipeline_lookahead", automatic(mask, safe));
        set(args, "onyx_fast_recorder", !safe && enabled(mask, FAST));
        set(args, "gta4_extra_frames_in_flight", !safe && enabled(mask, AHEAD) ? 1 : 0);
        set(args, "android_pin_hot_threads", !safe && enabled(mask, PIN));
        set(args, "gta4_thread_pinning", 0);
        set(args, "onyx_texture_retention_frames", !safe && enabled(mask, CACHE) ? 900 : 600);
        set(args, "gta4_streaming_prefetch_pending_limit", !safe && enabled(mask, STREAM) ? 128 : 256);
    }
}
