package com.libertyrecomp;

public final class OnyxTimingSummaryTest {
    private static final String HEADER =
            "kind,epoch,serial,frame,fps,clock_ns,queue_host_ns,queue_call_ns\n";

    private static void check(boolean condition, String message) {
        if (!condition) throw new AssertionError(message);
    }

    public static void main(String[] args) throws Exception {
        StringBuilder csv = new StringBuilder(HEADER);
        for (int i = 1; i <= 1001; i++) {
            long ns = i * 33333333L;
            csv.append("queue,1,").append(i).append(',').append(i)
                    .append(",30,").append(ns).append(',').append(ns).append(",1000000\n");
        }
        csv.append("queue,1,1001,1001,30,33399999999,33399999999,1000000\n")
           .append("queue,1,1002,1002,30,35000000000,35000000000,1000000\n")
           .append("queue,2,1,1,30,36000000000,36000000000,1000000\n")
           .append("feedback,1,1,1,30,100000000,99000000,0\n")
           .append("feedback,1,2,2,30,150000000,140000000,0\n")
           .append("partial,line\n");
        String report = OnyxTimingSummary.summarize(csv.toString());
        check(report.contains("intervals: 1000; repeated publication rows: 1"), report);
        check(report.contains("gaps >1000 ms (excluded from statistics): 1"), report);
        check(report.contains("1% low: 30.00/s; 0.1% low: 30.00/s"), report);
        check(report.contains("Distinct publication rate: 20.00/s"), report);
        check(report.contains("Malformed/partial rows skipped: 1"), report);
        String empty = OnyxTimingSummary.summarize(HEADER);
        check(empty.contains("No usable intervals."), empty);
        boolean rejected = false;
        try { OnyxTimingSummary.summarize("not the header"); }
        catch (java.io.IOException expected) { rejected = true; }
        check(rejected, "bad schema accepted");
        System.out.println("Onyx timing summary tests passed.");
    }
}
