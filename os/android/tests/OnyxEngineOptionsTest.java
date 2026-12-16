package com.libertyrecomp;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

public final class OnyxEngineOptionsTest {
    static void check(boolean b) { if (!b) throw new AssertionError("engine option invariant"); }
    public static void main(String[] unused) {
        List<String> args = new ArrayList<>(Arrays.asList("--gta4_frame_limit=120",
            "--gta4_extra_frames_in_flight=2", "--gta4_extra_frames_in_flight=0",
            "--gta4_shadow_distance_scale=1.0"));
        OnyxEngineOptions.apply(args, OnyxEngineOptions.DEFAULT, false);
        check(args.contains("--gta4_frame_limit=120"));
        check(args.contains("--gta4_shadow_distance_scale=1.0"));
        check(args.contains("--gta4_extra_frames_in_flight=1"));
        check(args.stream().filter(x -> x.startsWith("--gta4_extra_frames_in_flight=")).count() == 1);
        check(args.contains("--android_pin_hot_threads=false"));
        List<String> before = new ArrayList<>(args);
        OnyxEngineOptions.apply(args, OnyxEngineOptions.MANUAL, false);
        check(args.equals(before));
        OnyxEngineOptions.apply(args, 127, true);
        check(args.contains("--gta4_extra_frames_in_flight=0"));
        check(args.contains("--onyx_fast_recorder=false"));
        check(args.contains("--onyx_texture_retention_frames=600"));
        check(args.contains("--gta4_streaming_prefetch_pending_limit=256"));
        check(args.contains("--gta4_frame_limit=120"));
        System.out.println("OnyxEngineOptionsTest PASS");
    }
}
