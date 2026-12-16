package com.libertyrecomp;

import android.app.ActivityManager;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.os.BatteryManager;
import android.os.Build;
import android.os.PowerManager;
import android.util.Log;
import java.io.File;
import java.io.FileOutputStream;
import java.io.OutputStreamWriter;
import java.io.PrintWriter;
import java.nio.charset.StandardCharsets;

/** Best-effort, read-only public Android thermal and memory observations. */
final class OnyxSystemCapture {
    private static Thread worker;
    static synchronized void start(Context context, File root) {
        if (root == null) return;
        if (worker != null && worker.isAlive()) return;
        Context app = context.getApplicationContext();
        worker = new Thread(() -> {
            ActivityManager am = (ActivityManager) app.getSystemService(Context.ACTIVITY_SERVICE);
            PowerManager pm = (PowerManager) app.getSystemService(Context.POWER_SERVICE);
            try (PrintWriter out = new PrintWriter(new OutputStreamWriter(
                    new FileOutputStream(new File(root, "onyx-system.csv")), StandardCharsets.UTF_8))) {
                out.println("clock_ns,available_ram_bytes,total_ram_bytes,low_memory,thermal_status,battery_temp_tenths_c");
                for (int i = 0; i < 900 && !Thread.currentThread().isInterrupted(); i++) {
                    long available = -1, total = -1;
                    int low = -1, thermal = -1, battery = -1;
                    try {
                        if (am != null) {
                            ActivityManager.MemoryInfo info = new ActivityManager.MemoryInfo();
                            am.getMemoryInfo(info);
                            available = info.availMem;
                            total = info.totalMem;
                            low = info.lowMemory ? 1 : 0;
                        }
                    } catch (RuntimeException ignored) {}
                    try {
                        if (pm != null && Build.VERSION.SDK_INT >= 29) thermal = pm.getCurrentThermalStatus();
                    } catch (RuntimeException ignored) {}
                    try {
                        Intent status = app.registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
                        if (status != null) battery = status.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, -1);
                    } catch (RuntimeException ignored) {}
                    out.println(System.nanoTime() + "," + available + "," + total + "," + low + "," + thermal + "," + battery);
                    out.flush();
                    if (out.checkError()) break;
                    Thread.sleep(2000);
                }
            } catch (InterruptedException ignored) {
                Thread.currentThread().interrupt();
            } catch (Exception e) {
                Log.w("LibertyRecomp", "Optional system capture unavailable", e);
            }
        }, "OnyxSystemCapture");
        worker.setDaemon(true);
        worker.start();
    }
    static synchronized void stop() {
        if (worker != null) worker.interrupt();
    }
}
