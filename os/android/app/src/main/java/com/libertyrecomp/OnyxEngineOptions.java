package com.libertyrecomp;

import java.util.List;

/** Launch-only switches; never writes game settings, saves, or driver files. */
final class OnyxEngineOptions {
    static final String KEY = "onyx_ultimate_options";
    static final int FAST = 1, AHEAD = 2, PIN = 4, CACHE = 8, STREAM = 16, DETAIL = 32, MANUAL = 64;
    static final int DEFAULT = FAST | AHEAD | DETAIL;
    static final int[] FLAGS = {FAST, AHEAD, PIN, CACHE, STREAM, DETAIL, MANUAL};
    static final String[] LABELS = {
        "Optimized recorder (recommended)",
        "One extra frame in flight (may add input latency)",
        "Fast-core affinity (experimental; V2 did not prove a speedup)",
        "Longer texture cache if GPU budget permits (more memory)",
        "Limit speculative city prefetch (experimental)",
        "Sparse detailed diagnostics during capture only",
        "Use manual engine arguments instead of switches"
    };

    static boolean enabled(int mask, int flag) { return (mask & flag) != 0; }
    static void set(List<String> args, String name, Object value) {
        String prefix = "--" + name + "=";
        args.removeIf(a -> a.startsWith(prefix));
        args.add(prefix + value);
    }

    static void apply(List<String> args, int mask, boolean safe) {
        if (enabled(mask, MANUAL) && !safe) return;
        set(args, "onyx_fast_recorder", !safe && enabled(mask, FAST));
        set(args, "gta4_extra_frames_in_flight", !safe && enabled(mask, AHEAD) ? 1 : 0);
        set(args, "android_pin_hot_threads", !safe && enabled(mask, PIN));
        set(args, "gta4_thread_pinning", 0);
        set(args, "onyx_texture_retention_frames", !safe && enabled(mask, CACHE) ? 900 : 600);
        set(args, "gta4_streaming_prefetch_pending_limit", !safe && enabled(mask, STREAM) ? 192 : 256);
    }
}
