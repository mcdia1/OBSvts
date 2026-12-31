#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Host lifecycle checks for ObsFaceCapture. No Android device or camera is emulated here."""
from pathlib import Path
import subprocess
import tempfile

JAVA = Path(__file__).resolve().parents[2] / "obs-studio/frontend/cmake/android/java/com/obsproject/studio"

# The worker is a deterministic queue. Late foreground and camera callbacks can be injected
# at precise points, including after cancellation but before cleanup runs.
STUBS = {
    "android.app.Activity": """extends android.content.Context {
        public boolean isFinishing() { return false; }
        public boolean isDestroyed() { return false; }
    }""",
    "android.content.Context": """{
        public Context getApplicationContext() { return this; }
        public <T> T getSystemService(Class<T> c) {
            try { return c.getConstructor().newInstance(); } catch(Exception e) { throw new AssertionError(e); }
        }
    }""",
    "android.graphics.ImageFormat": "{ public static final int YUV_420_888=35; }",
    "android.hardware.camera2.CameraManager": """{
        public String[] getCameraIdList() { return new String[]{"f"}; }
        public CameraCharacteristics getCameraCharacteristics(String id) { return new CameraCharacteristics(); }
    }""",
    "android.hardware.camera2.CameraCharacteristics": """{
        public static final int LENS_FACING_FRONT=0;
        public static final Integer LENS_FACING=0, SENSOR_ORIENTATION=270;
        public static final android.util.Range<Integer>[] CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES=null;
        public static final android.hardware.camera2.params.StreamConfigurationMap SCALER_STREAM_CONFIGURATION_MAP =
            new android.hardware.camera2.params.StreamConfigurationMap();
        public <T> T get(T field) { return field; }
    }""",
    "android.hardware.camera2.params.StreamConfigurationMap": """{
        public android.util.Size[] getOutputSizes(int f) {
            return new android.util.Size[]{new android.util.Size(640,480),new android.util.Size(320,240)};
        }
    }""",
    "android.hardware.display.DisplayManager": """{
        public android.view.Display getDisplay(int id) { return new android.view.Display(); }
    }""",
    "android.view.Display": "{ public static int DEFAULT_DISPLAY=0; public int getRotation(){return 1;} }",
    "android.media.Image": """implements AutoCloseable {
        public boolean closed;
        public long getTimestamp() { return android.os.SystemClock.now * 1000000; }
        public void close() { closed=true; }
    }""",
    "android.media.ImageReader": """implements AutoCloseable {
        public static ImageReader instance;
        public static ImageReader newInstance(int w,int h,int f,int max) {
            instance=new ImageReader(); instance.width=w; return instance;
        }
        int width;
        java.util.function.Consumer<ImageReader> listener;
        Image image;
        public Image send() { image=new Image(); listener.accept(this); return image; }
        public void setOnImageAvailableListener(java.util.function.Consumer<ImageReader> l, android.os.Handler h){listener=l;}
        public Image acquireLatestImage(){return image;}
        public int getWidth(){return width;}
        public int getHeight(){return width*3/4;}
        public Object getSurface(){return this;}
        public void close(){instance=null;}
    }""",
    "android.os.Build": "{ public static class VERSION {public static int SDK_INT=36;} }",
    "android.os.Handler": """{
        public static final java.util.Deque<Runnable> queue=new java.util.ArrayDeque<>();
        public Handler(Object looper){}
        public void post(Runnable r){queue.add(r);}
        public void postAtFrontOfQueue(Runnable r){queue.addFirst(r);}
        public void postDelayed(Runnable r,long ms){}
        public static void flush(){while(!queue.isEmpty()) queue.remove().run();}
    }""",
    "android.os.HandlerThread": """{
        public HandlerThread(String name){} public void start(){} public void quit(){}
        public Object getLooper(){return this;}
    }""",
    "android.os.SystemClock": "{public static long now=1000; public static long elapsedRealtime(){return now;}}",
    "android.util.Log": "{ public static void i(String t,String s){} public static void w(String t,String s,Throwable e){} }",
    "android.util.Size": """{
        int w,h; public Size(int w,int h){this.w=w;this.h=h;}
        public int getWidth(){return w;} public int getHeight(){return h;}
    }""",
    "android.util.Range": "<T> { public T getLower(){return null;} public T getUpper(){return null;} }",
}

TEST = """
package com.obsproject.studio;
import android.app.Activity;
import android.content.Context;
import android.media.Image;
import android.media.ImageReader;
import android.os.Handler;
import android.os.SystemClock;
import java.util.function.Consumer;

class ObsForegroundService {
    static boolean visible=true;
    static long owner;
    static boolean isAppInForeground(){return visible;}
    static boolean acquireFaceForeground(Context ctx,long id){assert ObsFaceCapture.sessionId()==id; owner=id; return true;}
    static void releaseFaceForeground(Context ctx,long id){if(owner==id) owner=0;}
    static void postBackgroundAlert(Context ctx,String title,String text){}
}
class ObsCameraHost {
    static int opens, closes;
    static Consumer<String> error;
    static long startAnalysis(Context ctx,String id,Object s,int lo,int hi,Consumer<String> cb){
        assert ObsForegroundService.owner!=0;
        assert opens==closes;
        error=cb;
        return ++opens;
    }
    static void stop(long id,String reason){if(id!=0) assert ++closes==id;}
}
class ObsPermissionHost {
    static boolean allowed;
    static boolean hasCameraPermission(Context ctx){return allowed;}
    static int requestCamera(Activity activity){return 1;}
}
class ObsFaceAnalyzer implements AutoCloseable {
    static int created, analyzed, closed;
    ObsFaceAnalyzer(Context ctx,long id){created++;}
    void analyze(Image image,int degrees,long ms){assert !image.closed && degrees==0; analyzed++;}
    public void close(){closed++;}
}
class Test {
    public static void main(String[] args){
        Activity activity=new Activity();
        assert !ObsFaceCapture.start(activity,true,false);
        assert !ObsFaceCapture.isActive();
        ObsPermissionHost.allowed=true;
        assert ObsFaceCapture.start(activity,true,false);
        long first=ObsFaceCapture.sessionId();
        Handler.flush();
        assert ObsCameraHost.opens==0;
        ObsFaceCapture.foregroundChanged(first,true,"camera");
        ObsFaceCapture.stop();
        Handler.flush();
        assert ObsCameraHost.opens==0 && ObsForegroundService.owner==0;

        assert ObsFaceCapture.start(activity,true,false);
        long second=ObsFaceCapture.sessionId();
        ObsFaceCapture.foregroundChanged(first,true,"camera");
        Handler.flush();
        assert ObsCameraHost.opens==0;
        ObsFaceCapture.foregroundChanged(second,true,"camera");
        ObsFaceCapture.foregroundChanged(second,true,"camera");
        Handler.flush();
        assert ObsCameraHost.opens==1 && ObsFaceAnalyzer.created==0;
        assert ImageReader.instance.getWidth()==320;
        ObsForegroundService.visible=false;
        ObsFaceCapture.visibilityChanged(false);
        assert ImageReader.instance.send().closed;
        assert ObsFaceCapture.status().contains("1 帧");
        ObsFaceCapture.projectionEnded();
        assert ObsFaceCapture.isActive();
        Consumer<String> stale=ObsCameraHost.error;
        ObsFaceCapture.stop();
        ObsFaceCapture.stop();
        Handler.flush();
        assert ImageReader.instance==null && ObsCameraHost.closes==1;
        assert !ObsFaceCapture.start(activity,false,true);

        ObsForegroundService.visible=true;
        assert ObsFaceCapture.start(activity,false,true);
        ObsFaceCapture.foregroundChanged(ObsFaceCapture.sessionId(),true,"camera");
        stale.accept("old error");
        Handler.flush();
        assert ImageReader.instance.getWidth()==640 && ObsFaceAnalyzer.created==1;
        assert ImageReader.instance.send().closed;
        assert ImageReader.instance.send().closed;
        SystemClock.now+=50;
        assert ImageReader.instance.send().closed;
        assert ObsFaceAnalyzer.analyzed==2;
        ObsFaceCapture.projectionEnded();
        assert ObsFaceCapture.isActive();
        ObsFaceCapture.setRecording(true);
        ObsFaceCapture.setRecording(false);
        ObsFaceCapture.projectionEnded();
        assert ObsFaceCapture.isActive();
        ObsFaceCapture.setRecording(true);
        ObsFaceCapture.projectionEnded();
        assert ObsFaceCapture.sessionId()==0;
        // Start the next model before the old worker has released the reader or lease.
        assert ObsFaceCapture.start(activity,false,false);
        ObsFaceCapture.foregroundChanged(ObsFaceCapture.sessionId(),true,"camera");
        Handler.flush();
        assert ObsCameraHost.closes==2 && ObsFaceAnalyzer.closed==1;
        assert ObsForegroundService.owner==ObsFaceCapture.sessionId();
        assert ImageReader.instance.getWidth()==320;
        ObsFaceCapture.projectionEnded();
        assert ObsFaceCapture.isActive();
        ObsCameraHost.error.accept("camera busy");
        Handler.flush();
        assert !ObsFaceCapture.isActive() && ObsFaceCapture.status().contains("camera busy");
        assert ObsCameraHost.opens==3 && ObsCameraHost.closes==3 && ObsForegroundService.owner==0;
        System.out.println("PASS ObsFaceCapture lifecycle (host doubles)");
    }
}
"""

if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for name, body in STUBS.items():
            package, cls = name.rsplit(".", 1)
            (root / f"{cls}.java").write_text(f"package {package}; public class {cls} {body}", encoding="utf-8")
        (root / "Test.java").write_text(TEST, encoding="utf-8")
        subprocess.run(["java", "com.sun.tools.javac.Main", "-encoding", "UTF-8", "-d", root,
                        JAVA / "ObsFaceCapture.java", *root.glob("*.java")], check=True)
        subprocess.run(["java", "-ea", "-cp", root, "com.obsproject.studio.Test"], check=True)
