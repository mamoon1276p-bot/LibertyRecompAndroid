package com.libertyrecomp;

import android.app.Activity;
import android.content.*;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.os.*;
import android.provider.MediaStore;
import android.system.Os;
import android.view.*;
import android.widget.*;
import org.json.*;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.util.zip.*;

public class MainActivity extends Activity {
    private static final String[] MODES = {"Qualcomm", "Onyx V1.2 auto", "Onyx V1.2 noubwc", "Onyx V1.2 gmem"};
    private static final Class<?>[] WORKERS = {Stock.class, Auto.class, NoUbwc.class, Gmem.class};
    private JSONArray results = new JSONArray();
    private int index = 0;
    private TextView status;
    private Button start, export;
    private boolean running = false;
    @Override public void onCreate(Bundle b) {
        super.onCreate(b);
        LinearLayout layout = new LinearLayout(this);
        layout.setOrientation(LinearLayout.VERTICAL);
        layout.setPadding(24,24,24,24);
        TextView title = new TextView(this);
        title.setText("ONYX GPU LAB / 0.1"); title.setTextSize(24);
        layout.addView(title);
        start = new Button(this); start.setText("Run all 4 tests");
        export = new Button(this); export.setText("Save JSON to Downloads"); export.setEnabled(false);
        status = new TextView(this);
        status.setText("Standalone Vulkan transfer / display test. No GTA files or system changes. Keep this app in foreground.");
        layout.addView(start); layout.addView(export);
        ScrollView scroll = new ScrollView(this); scroll.addView(status); layout.addView(scroll);
        setContentView(layout);
        start.setOnClickListener(v -> { results = new JSONArray(); index = 0; running=true; start.setEnabled(false); export.setEnabled(false); next(); });
        export.setOnClickListener(v -> save());
        if (b != null) {
            try { results = new JSONArray(b.getString("results","[]")); } catch (Exception ignored) {}
            index=b.getInt("index"); running=b.getBoolean("running");
            start.setEnabled(!running); export.setEnabled(!running && results.length()>0);
            showResults();
        }
    }
    @Override protected void onSaveInstanceState(Bundle b) {
        super.onSaveInstanceState(b); b.putString("results",results.toString()); b.putInt("index",index); b.putBoolean("running",running);
    }
    private void showResults() { try { status.setText(results.toString(2)); } catch(Exception ignored) {} }
    private void next() {
        showResults();
        if(index >= WORKERS.length) { running=false; start.setEnabled(true); export.setEnabled(true); save(); return; }
        startActivityForResult(new Intent(this, WORKERS[index]), 80+index);
    }
    @Override protected void onActivityResult(int req,int code,Intent data) {
        super.onActivityResult(req,code,data);
        if(req != 80+index || index >= MODES.length) return;
        JSONObject r;
        try { r = new JSONObject(data == null ? "{}" : data.getStringExtra("result")); }
        catch(Exception e) { r = new JSONObject(); }
        try { r.put("mode",MODES[index]); if(code!=RESULT_OK)r.put("worker","crash, timeout or cancelled"); } catch(Exception ignored) {}
        results.put(r); index++; next();
    }
    private void save() {
        try {
            JSONObject o=new JSONObject();
            o.put("lab_version","0.1"); o.put("device",Build.DEVICE); o.put("soc",Build.SOC_MODEL);
            o.put("android",Build.VERSION.RELEASE); o.put("tests",results);
            ContentValues cv=new ContentValues();
            cv.put(MediaStore.Downloads.DISPLAY_NAME,"Onyx-GPU-Lab-"+System.currentTimeMillis()+".json");
            cv.put(MediaStore.Downloads.MIME_TYPE,"application/json");
            cv.put(MediaStore.Downloads.RELATIVE_PATH,"Download");
            android.net.Uri uri=getContentResolver().insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI,cv);
            if(uri==null)throw new IOException("Downloads unavailable");
            try(OutputStream out=getContentResolver().openOutputStream(uri)) { out.write(o.toString(2).getBytes(StandardCharsets.UTF_8)); }
            Toast.makeText(this,"Saved Onyx GPU Lab JSON",Toast.LENGTH_LONG).show();
        } catch(Exception e) { Toast.makeText(this,e.toString(),Toast.LENGTH_LONG).show(); }
    }
    public static class Stock extends Worker { String flags(){return "";} boolean custom(){return false;} }
    public static class Auto extends Worker { String flags(){return "";} }
    public static class NoUbwc extends Worker { String flags(){return "noubwc";} }
    public static class Gmem extends Worker { String flags(){return "gmem";} }
    public abstract static class Worker extends Activity implements SurfaceHolder.Callback {
        private final Handler handler = new Handler(Looper.getMainLooper());
        private SurfaceView view;
        private boolean started=false, done=false;
        private final JSONObject result = new JSONObject();
        abstract String flags();
        boolean custom(){return true;}
        static native String nativeRun(Surface surface);
        @Override public void onCreate(Bundle b) {
            super.onCreate(b);
            view=new SurfaceView(this);
            setContentView(view); view.getHolder().addCallback(this);
            handler.postDelayed(() -> finishTest("timeout"),30000);
        }
        @Override public void surfaceCreated(SurfaceHolder holder) {
            if(started)return; started=true;
            new Thread(() -> {
                try {
                    Os.setenv("TU_DEBUG",flags(),true);
                    File dir=new File(getFilesDir(),"lab-"+getClass().getSimpleName());
                    if(!dir.isDirectory()&&!dir.mkdirs())throw new IOException("private dir");
                    String library="";
                    if(custom()) {
                        library="libvulkan_onyx.so";
                        File file=new File(dir,library);
                        try(ZipInputStream z=new ZipInputStream(getAssets().open("driver.zip"))) {
                            ZipEntry e; boolean found=false;
                            while((e=z.getNextEntry())!=null) {
                                if(!e.getName().equals(library))continue;
                                if(file.exists()) {file.setWritable(true); if(!file.delete())throw new IOException("old library");}
                                try(OutputStream out=new FileOutputStream(file)){ z.transferTo(out); }
                                found=true; break;
                            }
                            if(!found||file.length()==0||!file.setReadOnly())throw new IOException("driver asset invalid");
                        }
                    }
                    System.load(new File(getApplicationInfo().nativeLibraryDir,"libvulkan.so").getAbsolutePath());
                    String init=DriverBridge.nativeInit(getApplicationInfo().nativeLibraryDir,dir.getAbsolutePath(),library,custom(),false);
                    JSONObject identity=new JSONObject(init);
                    result.put("flags",flags()); result.put("driver",identity);
                    if(!identity.optBoolean("ok")) {handler.post(()->finishTest("driver initialization failed"));return;}
                    System.loadLibrary("onyxlab");
                    JSONObject nativeResult=new JSONObject(nativeRun(holder.getSurface()));
                    result.put("native",nativeResult);
                    if(nativeResult.optBoolean("present_submitted")) handler.postDelayed(()->readPixels(0),400);
                    else handler.post(()->finishTest("native test incomplete"));
                } catch(Throwable e) {handler.post(()->finishTest(e.toString()));}
            },"vulkan-test").start();
        }
        private void readPixels(int attempt) {
            if(done)return;
            Bitmap b=Bitmap.createBitmap(64,64,Bitmap.Config.ARGB_8888);
            try {
                PixelCopy.request(view,b,code->{
                    if(code!=PixelCopy.SUCCESS && attempt<2) {b.recycle();handler.postDelayed(()->readPixels(attempt+1),300);return;}
                    try {
                        result.put("pixelcopy_status",code);
                        if(code==PixelCopy.SUCCESS) {
                            int[] expected={Color.RED,Color.GREEN,Color.BLUE,Color.WHITE};
                            JSONArray samples=new JSONArray(); int mismatches=0;
                            for(int q=0;q<4;q++) {
                                int x=(q%2)*32+16,y=(q/2)*32+16;
                                for(int dy=-8;dy<=8;dy+=8)for(int dx=-8;dx<=8;dx+=8) {
                                    int got=b.getPixel(x+dx,y+dy),want=expected[q];
                                    if(Math.abs(Color.red(got)-Color.red(want))>20 || Math.abs(Color.green(got)-Color.green(want))>20 || Math.abs(Color.blue(got)-Color.blue(want))>20)mismatches++;
                                    samples.put(String.format("%08x",got));
                                }
                            }
                            result.put("pixel_mismatches",mismatches);result.put("pixel_samples",samples);
                            result.put("display_pattern_pass",mismatches==0);
                        }
                    } catch(Exception ignored) {}
                    b.recycle(); finishTest("done");
                },handler);
            } catch(Exception e){b.recycle();finishTest(e.toString());}
        }
        private void finishTest(String status) {
            if(done)return;done=true;
            try {result.put("worker_status",status);}catch(Exception ignored){}
            Intent i=new Intent(); i.putExtra("result",result.toString()); setResult(RESULT_OK,i);
            finish();
            // Destroy this process and its Vulkan loader after result delivery.
            handler.postDelayed(()->android.os.Process.killProcess(android.os.Process.myPid()),800);
        }
        @Override public void surfaceChanged(SurfaceHolder h,int f,int w,int x){}
        @Override public void surfaceDestroyed(SurfaceHolder h){}
    }
}
final class DriverBridge {
    static native String nativeInit(String nativeLibraryDir,String internalDriverDir,String driverFilename,boolean custom,boolean allowSystemFallback);
}
