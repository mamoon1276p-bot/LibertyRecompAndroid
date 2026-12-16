package com.libertyrecomp;

import android.content.Context;
import android.net.Uri;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

/** Explicit user-selected export. No storage permission, game data, or saves. */
final class OnyxPerformanceReport {
    private static final int MAX_CAPTURE_BYTES = 16 * 1024 * 1024;
    private static final int MAX_METADATA_BYTES = 256 * 1024;

    private static byte[] read(File file, int maximum) throws IOException {
        try (FileInputStream in = new FileInputStream(file);
             ByteArrayOutputStream out = new ByteArrayOutputStream()) {
            byte[] buffer = new byte[16384];
            int n;
            while ((n = in.read(buffer)) != -1) {
                if (out.size() + n > maximum)
                    throw new IOException("Capture exceeds size limit: " + file.getName());
                out.write(buffer, 0, n);
            }
            return out.toByteArray();
        }
    }

    private static void entry(ZipOutputStream zip, String name, byte[] data)
            throws IOException {
        zip.putNextEntry(new ZipEntry(name));
        zip.write(data);
        zip.closeEntry();
    }

    private static void optionalEntry(ZipOutputStream zip, File file, String name, int maximum)
            throws IOException {
        if (!file.isFile()) return;
        byte[] data;
        try {
            data = read(file, maximum);
        } catch (IOException e) {
            entry(zip, name + ".unavailable.txt",
                    e.toString().getBytes(StandardCharsets.UTF_8));
            return;
        }
        entry(zip, name, data);
    }

    static void write(Context context, File root, Uri destination) throws IOException {
        byte[] capture = read(new File(root, "onyx-present.csv"), MAX_CAPTURE_BYTES);
        String summary = OnyxTimingSummary.summarize(
                new String(capture, StandardCharsets.UTF_8));
        // Snapshot inputs first; a newly started game must not replace them
        // during export. The launcher disables Play while this worker runs.
        File launch = new File(root, "onyx-capture-launch.txt");
        File args = new File(root, "onyx-capture-args.txt");
        byte[] launchData = launch.isFile() ? read(launch, MAX_METADATA_BYTES) : null;
        byte[] argsData = args.isFile() ? read(args, MAX_METADATA_BYTES) : null;
        File power = new File(root, "onyx-power.csv");
        byte[] powerData = power.isFile() ? read(power, MAX_METADATA_BYTES) : null;
        OutputStream output = context.getContentResolver().openOutputStream(destination, "wt");
        if (output == null) throw new IOException("Cannot open export destination.");
        try (ZipOutputStream zip = new ZipOutputStream(output)) {
            entry(zip, "presentation.csv", capture);
            entry(zip, "summary.txt", summary.getBytes(StandardCharsets.UTF_8));
            if (launchData != null) entry(zip, "launch.txt", launchData);
            if (argsData != null) entry(zip, "args.txt", argsData);
            if (powerData != null) entry(zip, "power.csv", powerData);
            optionalEntry(zip, new File(root, "onyx-threads.csv"), "threads.csv", MAX_CAPTURE_BYTES);
            optionalEntry(zip, new File(root, "onyx-profile-arm.txt"), "profile-arm.txt", MAX_METADATA_BYTES);
            optionalEntry(zip, new File(root, "onyx-system.csv"), "system.csv", MAX_METADATA_BYTES);
            optionalEntry(zip, new File(root, "onyx-streaming.csv"), "streaming.csv", MAX_METADATA_BYTES);
            File diag = new File(root, "LibertyRecomp/Diagnostics");
            File flat = new File(diag, "native-performance-latest.csv");
            optionalEntry(zip, flat, "native-performance.csv", MAX_CAPTURE_BYTES);
            // The native renderer publishes the flat file last, after all details.
            if (flat.isFile()) {
                for (String name : new String[]{"native-performance-cpu.csv",
                        "native-performance-cpu-shaders.csv", "native-performance-frames.csv",
                        "native-performance-meta.json"}) {
                    optionalEntry(zip, new File(diag, name), name, MAX_CAPTURE_BYTES);
                }
            }
        }
    }
}
