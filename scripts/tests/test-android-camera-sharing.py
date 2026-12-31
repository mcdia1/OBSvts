#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the Camera2 owner queue and request construction with host-side doubles."""
from pathlib import Path
import subprocess
import tempfile

JAVA = Path(__file__).resolve().parents[2] / "obs-studio/frontend/cmake/android/java/com/obsproject/studio"
STUBS = {
    "android.annotation.SuppressLint": '@interface SuppressLint { String value(); }',
    "android.content.Context": """class Context {
        public static final String CAMERA_SERVICE="camera";
        public Object getSystemService(String name){return new android.hardware.camera2.CameraManager();}
    }""",
    "android.os.Build": "class Build {public static class VERSION {public static int SDK_INT=36;}}",
    "android.os.HandlerThread": """class HandlerThread extends Thread {
        public HandlerThread(String s){} public Object getLooper(){return this;}
    }""",
    "android.os.Handler": """class Handler {
        public Handler(Object looper){}
        static java.util.Deque<Runnable> queue=new java.util.ArrayDeque<>();
        public boolean post(Runnable r){return queue.add(r);}
        public static void flush(){while(!queue.isEmpty())queue.remove().run();}
    }""",
    "android.util.Log": "class Log { public static void i(String t,String s){} public static void w(String t,String s){} }",
    "android.util.Range": "class Range<T> {public T upper; public Range(T a,T b){upper=b;}}",
    "android.view.Surface": """class Surface {
        boolean closed;
        public boolean isValid(){return !closed;}
        public void release(){closed=true;}
    }""",
    "android.hardware.camera2.CameraAccessException": "class CameraAccessException extends Exception {}",
    "android.hardware.camera2.CameraManager": """class CameraManager {
        public static int opens, closes;
        public void openCamera(String id,CameraDevice.StateCallback cb,android.os.Handler h)
                throws CameraAccessException {
            assert opens++==closes;
            CameraDevice d=new CameraDevice();
            d.onClose=()->h.post(()->{closes++; cb.onClosed(d);});
            h.post(()->cb.onOpened(d));
        }
    }""",
    "android.hardware.camera2.CameraDevice": """class CameraDevice {
        public static int TEMPLATE_RECORD=1;
        public static boolean reject;
        Runnable onClose;
        public static abstract class StateCallback {
            public abstract void onOpened(CameraDevice d);
            public abstract void onClosed(CameraDevice d);
            public abstract void onDisconnected(CameraDevice d);
            public abstract void onError(CameraDevice d,int e);
        }
        public void close(){onClose.run();}
        public CaptureRequest.Builder createCaptureRequest(int type) throws CameraAccessException {
            return new CaptureRequest.Builder();
        }
        public void createCaptureSession(android.hardware.camera2.params.SessionConfiguration c)
                throws CameraAccessException {
            CameraCaptureSession s=new CameraCaptureSession();
            s.outputs=c.outputs;
            c.executor.execute(()->{
                if(reject && s.outputs.size()==2)c.cb.onConfigureFailed(s);
                else c.cb.onConfigured(s);
            });
        }
    }""",
    "android.hardware.camera2.CameraCaptureSession": """class CameraCaptureSession {
        public static abstract class StateCallback {
            public abstract void onConfigured(CameraCaptureSession s);
            public abstract void onConfigureFailed(CameraCaptureSession s);
        }
        public static CaptureRequest latest;
        public static boolean reject;
        java.util.List<android.hardware.camera2.params.OutputConfiguration> outputs;
        boolean closed;
        public void close(){closed=true;}
        public void stopRepeating(){}
        public void setRepeatingRequest(CaptureRequest r,Object callback,android.os.Handler h){
            assert !closed && r.targets.size()==outputs.size();
            for(var out:outputs)assert out.target.isValid() && r.targets.contains(out.target);
            if(reject && outputs.size()==2)throw new IllegalArgumentException();
            latest=r;
        }
    }""",
    "android.hardware.camera2.CameraConstrainedHighSpeedCaptureSession": """class CameraConstrainedHighSpeedCaptureSession
            extends CameraCaptureSession {
        public java.util.List<CaptureRequest> createHighSpeedRequestList(CaptureRequest r){return null;}
        public void setRepeatingBurst(java.util.List<CaptureRequest> r,Object c,android.os.Handler h){}
    }""",
    "android.hardware.camera2.CaptureRequest": """class CaptureRequest {
        public static int CONTROL_MODE=1,CONTROL_MODE_AUTO=0,CONTROL_AE_TARGET_FPS_RANGE=2,CONTROL_ZOOM_RATIO=3;
        public float zoom;
        public int fps;
        public java.util.Set<android.view.Surface> targets=new java.util.HashSet<>();
        public static class Builder {
            CaptureRequest r=new CaptureRequest();
            public void addTarget(android.view.Surface s){r.targets.add(s);}
            public void set(int k,Object v) {
                if(k==3)r.zoom=(float)v;
                if(k==2)r.fps=(int)((android.util.Range<?>)v).upper;
            }
            public CaptureRequest build(){return r;}
        }
    }""",
    "android.hardware.camera2.params.DynamicRangeProfiles": "class DynamicRangeProfiles {public static long HDR10=1, HLG10=2;}",
    "android.hardware.camera2.params.OutputConfiguration": """class OutputConfiguration {
        public android.view.Surface target;
        public OutputConfiguration(android.view.Surface s){target=s;}
        public void setDynamicRangeProfile(long p){}
    }""",
    "android.hardware.camera2.params.SessionConfiguration": """class SessionConfiguration {
        public static int SESSION_HIGH_SPEED=1,SESSION_REGULAR=0;
        public java.util.List<OutputConfiguration> outputs;
        public java.util.concurrent.Executor executor;
        public android.hardware.camera2.CameraCaptureSession.StateCallback cb;
        public SessionConfiguration(int type,java.util.List<OutputConfiguration> o,java.util.concurrent.Executor e,
            android.hardware.camera2.CameraCaptureSession.StateCallback c){outputs=o; executor=e; cb=c;}
        public void setSessionParameters(android.hardware.camera2.CaptureRequest r){}
    }""",
}

TEST = """
package com.obsproject.studio;
import android.os.Handler;
import android.content.Context;
import android.view.Surface;
import android.hardware.camera2.*;
import static com.obsproject.studio.ObsCameraHost.*;
class ObsFaceCapture { static int alerts; static void reportConflict(){alerts++;} }
class Test {
    static int failures;
    static long open(boolean face) {
        return face ? startAnalysis(new Context(),"f",new Surface(),15,15,s->failures++) :
                      start(new Context(),"f",new Surface(),30,30,false,true,1.5f,DR_SDR);
    }
    static void check(int outputs,int fps,float zoom) {
        Handler.flush();
        CaptureRequest r=CameraCaptureSession.latest;
        assert r.targets.size()==outputs && r.fps==fps && r.zoom==zoom;
        assert r.targets.stream().allMatch(Surface::isValid);
    }
    public static void main(String[] args) {
        for(boolean faceFirst:new boolean[]{true,false}) {
            long a=open(faceFirst);
            check(1,faceFirst?15:30,faceFirst?1:1.5f);
            int opens=CameraManager.opens;
            long b=open(!faceFirst);
            check(2,30,1.5f);
            assert CameraManager.opens==opens && getState(a)==3 && getState(b)==3;
            setZoomRatio(faceFirst?b:a,2);
            check(2,30,2);
            stop(b,"remove second");
            check(1,faceFirst?15:30,faceFirst?1:2);
            b=open(!faceFirst);
            check(2,30,faceFirst?1.5f:2);
            stop(a,"remove owner");
            check(1,faceFirst?30:15,faceFirst?1.5f:1);
            assert getState(b)==3;
            stop(b,"done");
            Handler.flush();
        }
        assert failures==0;
        for(int mode=0;mode<2;mode++) {
            CameraDevice.reject=mode==0;
            CameraCaptureSession.reject=mode==1;
            long source=open(false);
            long analysis=open(true);
            check(1,30,1.5f);
            assert getState(analysis)==2 && getState(source)==3 && failures==mode+1;
            stop(analysis,"rejected");
            stop(source,"done");
            Handler.flush();
        }
        long face=open(true);
        check(1,15,1);
        long hdr=start(new Context(),"f",new Surface(),30,30,false,false,1,DR_HDR10);
        check(1,15,1);
        assert getState(hdr)==2 && ObsFaceCapture.alerts==1;
        stop(hdr,"rejected");
        stop(face,"done");
        Handler.flush();
        assert CameraManager.opens==CameraManager.closes;
        System.out.println("PASS Camera2 shared outputs, zoom, teardown, failed configure/request and HDR fallback");
    }
}
"""

if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for name, body in STUBS.items():
            package, cls = name.rsplit(".", 1)
            (root / f"{cls}.java").write_text(f"package {package}; public {body}", encoding="utf-8")
        # Omit only the unrelated camera enumeration methods and their imports.
        source = (JAVA / "ObsCameraHost.java").read_text(encoding="utf-8")
        source = source[:source.index("    private static void invalidateCache")] + source[source.index("    private static String dynamicRangeName"):]
        source = "\n".join(line for line in source.splitlines()
                           if not line.startswith("import android.") or line[7:-1] in STUBS)
        (root / "ObsCameraHost.java").write_text(source, encoding="utf-8")
        (root / "Test.java").write_text(TEST, encoding="utf-8")
        subprocess.run(["java", "com.sun.tools.javac.Main", "-encoding", "UTF-8", "-d", root,
                        *root.glob("*.java")], check=True)
        subprocess.run(["java", "-ea", "-cp", root, "com.obsproject.studio.Test"], check=True)
