package com.libertyrecomp;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import static com.libertyrecomp.OnyxEngineOptions.*;

public final class OnyxEngineOptionsTest {
    private static void check(boolean ok) {
        if (!ok) throw new AssertionError("engine option invariant");
    }
    public static void main(String[] unused) {
        check(DEFAULT == defaultsFor("onyx") && defaultsFor("elsewhere") == FAST);
        check(FLAGS.length == LABELS.length);
        check(safeMode(List.of("--gta4_safe_mode=1")));
        check(safeMode(List.of("--gta4_safe_mode=true")));
        check(!safeMode(List.of("--gta4_safe_mode=false")));
        List<String> defaults = new ArrayList<>();
        apply(defaults, DEFAULT, false);
        check(defaults.containsAll(List.of("--resolution=1080p", "--gta4_frame_limit=60",
                "--gta4_extra_frames_in_flight=0", "--onyx_pipeline_lookahead=true",
                "--android_pin_hot_threads=false", "--onyx_texture_retention_frames=600",
                "--gta4_streaming_prefetch_pending_limit=128")));
        check(!enabled(DEFAULT, DETAIL));
        List<String> base = Arrays.asList("--gta4_frame_limit=120", "--resolution=1440p",
                "--gta4_extra_frames_in_flight=2", "--gta4_extra_frames_in_flight=0",
                "--gta4_shadow_distance_scale=1.0", "--gta4_native_shadow_interval=1",
                "--gta4_native_water_reflection_interval=1",
                "--gta4_native_environment_reflection_interval=1");
        for (int mask = 0; mask < 512; mask++) {
            for (boolean safe : new boolean[]{false, true}) {
                List<String> args = new ArrayList<>(base);
                apply(args, mask, safe);
                check(args.containsAll(base.subList(0,2)) && args.containsAll(base.subList(4,8)));
                if (enabled(mask, MANUAL) && !safe) {
                    check(args.equals(base) && !automatic(mask, safe));
                    continue;
                }
                check(args.contains("--onyx_pipeline_lookahead=" + (!safe && enabled(mask, AUTO))));
                check(args.contains("--gta4_extra_frames_in_flight=" +
                        (!safe && enabled(mask, AHEAD) ? 1 : 0)));
                check(args.stream().filter(x -> x.startsWith("--gta4_extra_frames_in_flight=")).count() == 1);
                check(!args.contains("--resolution=1080p") && !args.contains("--gta4_frame_limit=60"));
                if (safe) check(args.containsAll(List.of("--onyx_fast_recorder=false",
                        "--onyx_texture_retention_frames=600",
                        "--gta4_streaming_prefetch_pending_limit=256")));
                List<String> before = new ArrayList<>(args);
                apply(args, mask, safe);
                check(args.equals(before));
            }
        }
        List<String> explicit = new ArrayList<>(List.of("--video_mode_width=1920"));
        apply(explicit, DEFAULT, false);
        check(!explicit.contains("--resolution=1080p"));
        List<String> safeDefaults = new ArrayList<>();
        apply(safeDefaults, DEFAULT, true);
        check(!safeDefaults.contains("--resolution=1080p") && !safeDefaults.contains("--gta4_frame_limit=60"));
        System.out.println("Onyx engine options PASS (1024 mask and safe-mode combinations)");
    }
}
