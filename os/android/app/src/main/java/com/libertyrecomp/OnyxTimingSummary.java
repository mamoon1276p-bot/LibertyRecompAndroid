package com.libertyrecomp;

import java.io.BufferedReader;
import java.io.IOException;
import java.io.StringReader;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;

/** Summarizes distinct publications, never equates queue timing with scanout. */
final class OnyxTimingSummary {
    private static final double MAX_INTERVAL_MS = 1000.0;
    private static final String HEADER =
            "kind,epoch,serial,frame,fps,clock_ns,queue_host_ns,queue_call_ns";

    private static final class Series {
        final List<Double> intervals = new ArrayList<>();
        final List<Double> calls = new ArrayList<>();
        long epoch = -1, serial, clock;
        int fps;
        int rows, repeats, outOfOrder, gaps, boundaries;

        void add(long e, long s, int f, long ns, long callNs) {
            rows++;
            if (callNs > 0) calls.add(callNs / 1e6);
            if (epoch != e || fps != f) {
                if (epoch != -1) boundaries++;
                epoch = e;
                fps = f;
                serial = s;
                clock = ns;
                return;
            }
            if (s == serial) {
                repeats++;
                return;
            }
            if (s < serial || ns <= clock) {
                outOfOrder++;
                return;
            }
            double ms = (ns - clock) / 1e6;
            serial = s;
            clock = ns;
            if (ms > MAX_INTERVAL_MS) {
                gaps++;
                return;
            }
            intervals.add(ms);
        }

        String describe(String name) {
            Collections.sort(intervals);
            Collections.sort(calls);
            StringBuilder b = new StringBuilder(name).append('\n');
            b.append("Rows: ").append(rows).append("; intervals: ").append(intervals.size())
                    .append("; repeated publication rows: ").append(repeats)
                    .append("; out-of-order rows: ").append(outOfOrder)
                    .append("; epoch/FPS boundaries: ").append(boundaries)
                    .append("; gaps >1000 ms (excluded from statistics): ").append(gaps).append('\n');
            if (intervals.isEmpty()) b.append("No usable intervals.\n");
            else {
                double sum = 0;
                for (double ms : intervals) sum += ms;
                b.append(String.format(Locale.ROOT,
                        "Distinct publication rate: %.2f/s; mean interval: %.2f ms; p95: %.2f ms; "
                        + "p99: %.2f ms; worst included: %.2f ms%n",
                        1000.0 * intervals.size() / sum, sum / intervals.size(),
                        percentile(intervals, .95), percentile(intervals, .99),
                        intervals.get(intervals.size() - 1)));
                b.append("1% low: ").append(low(intervals, .01, 100))
                        .append("; 0.1% low: ").append(low(intervals, .001, 1000)).append('\n');
            }
            if (!calls.isEmpty()) b.append(String.format(Locale.ROOT,
                    "Queue acquisition + present call p95: %.2f ms; p99: %.2f ms%n",
                    percentile(calls, .95), percentile(calls, .99)));
            return b.append('\n').toString();
        }
    }

    private static double percentile(List<Double> sorted, double p) {
        return sorted.get(Math.max(0, (int) Math.ceil(p * sorted.size()) - 1));
    }

    private static String low(List<Double> sorted, double fraction, int minimum) {
        if (sorted.size() < minimum) return "insufficient samples";
        int n = Math.max(1, (int) Math.ceil(sorted.size() * fraction));
        double sum = 0;
        for (int i = sorted.size() - n; i < sorted.size(); i++) sum += sorted.get(i);
        return String.format(Locale.ROOT, "%.2f/s", 1000.0 * n / sum);
    }

    static String summarize(String csv) throws IOException {
        Series queue = new Series(), feedback = new Series();
        int malformed = 0;
        try (BufferedReader reader = new BufferedReader(new StringReader(csv))) {
            if (!HEADER.equals(reader.readLine())) throw new IOException("Unexpected capture schema");
            String line;
            while ((line = reader.readLine()) != null) {
                String[] v = line.split(",", -1);
                try {
                    if (v.length != 8) throw new IllegalArgumentException();
                    Series series = "queue".equals(v[0]) ? queue
                            : "feedback".equals(v[0]) ? feedback : null;
                    if (series == null) throw new IllegalArgumentException();
                    long epoch = Long.parseLong(v[1]), serial = Long.parseLong(v[2]);
                    long frame = Long.parseLong(v[3]), clock = Long.parseLong(v[5]);
                    int fps = Integer.parseInt(v[4]);
                    long queueClock = Long.parseLong(v[6]), call = Long.parseLong(v[7]);
                    if (epoch < 0 || serial <= 0 || frame < 0 || fps < 0 || clock <= 0
                            || queueClock < 0 || call < 0) throw new IllegalArgumentException();
                    series.add(epoch, serial, fps, clock, call);
                } catch (IllegalArgumentException e) {
                    malformed++;
                }
            }
        }
        return "Onyx performance capture (schema 1)\n"
                + "Statistics use distinct publication serials within the same epoch and FPS setting.\n"
                + "1% and 0.1% low = inverse mean of slowest 1%/0.1% intervals.\n"
                + "Long gaps may be pauses OR severe stalls; inspect raw CSV.\n"
                + "Includes loading/menu time. Last buffered rows may be missing after abrupt exit.\n"
                + "No CPU/GPU execution utilization or temperature is inferred from these intervals.\n"
                + "Malformed/partial rows skipped: " + malformed + "\n\n"
                + queue.describe("Host queue timing (not actual displayed FPS)")
                + feedback.describe("Driver-reported display timing (when supported)");
    }
}
