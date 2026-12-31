/* SPDX-License-Identifier: GPL-2.0-or-later */
package com.obsproject.studio;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.media.Image;
import android.os.SystemClock;
import android.util.Log;

import com.google.mediapipe.framework.image.BitmapImageBuilder;
import com.google.mediapipe.framework.image.MPImage;
import com.google.mediapipe.tasks.core.BaseOptions;
import com.google.mediapipe.tasks.core.Delegate;
import com.google.mediapipe.tasks.vision.core.ImageProcessingOptions;
import com.google.mediapipe.tasks.vision.core.RunningMode;
import com.google.mediapipe.tasks.vision.facelandmarker.FaceLandmarker;
import com.google.mediapipe.tasks.vision.facelandmarker.FaceLandmarkerResult;
import com.google.mediapipe.tasks.components.containers.Category;
import com.google.mediapipe.tasks.components.containers.NormalizedLandmark;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.channels.FileChannel;
import java.util.List;
import java.util.concurrent.atomic.AtomicReference;

public final class ObsFaceAnalyzer implements AutoCloseable {
    private static final String TASK_ASSET = "face_landmarker.task";
    private static volatile ObsFaceAnalyzer current;
    private static volatile String model;
    private static volatile boolean calibrating, useGpu;
    private final long session;
    private final String key;
    private final SharedPreferences prefs;
    private final FaceSignals signals;
    private final FaceLandmarker landmarker;
    private final AtomicReference<MPImage> inFlight = new AtomicReference<>();
    private volatile String failure, state = "";
    private volatile long submitted, lastResult = -1;
    private long logged;
    private int[] pixels;

    public static void configure(String path, boolean calibration, boolean gpu) {
        model = path;
        calibrating = calibration;
        useGpu = gpu;
    }

    private boolean active() {
        return this == current && session == ObsFaceCapture.sessionId();
    }

    public static float[] latest() {
        ObsFaceAnalyzer a = current;
        return a != null && a.active() ? a.signals.latest(SystemClock.elapsedRealtime()) : null;
    }

    public static String status() {
        ObsFaceAnalyzer a = current;
        if (a == null || !a.active()) return "";
        if (a.failure != null) return a.failure;
        if (a.lastResult < 0) return a.state.isEmpty() ? "等待人脸检测" : a.state;
        return SystemClock.elapsedRealtime()-a.lastResult > 800 ? "已丢失人脸，等待恢复" : a.state;
    }

    public ObsFaceAnalyzer(Context app, long sessionId) throws IOException {
        session = sessionId;
        key = model;
        prefs = app.getSharedPreferences("face-calibration-v1", Context.MODE_PRIVATE);
        signals = new FaceSignals(calibrating, prefs.getString(key, null));
        File root = app.getExternalFilesDir(null);
        File task = root == null ? null : new File(root, TASK_ASSET);
        BaseOptions.Builder options = BaseOptions.builder().setDelegate(useGpu ? Delegate.GPU : Delegate.CPU);
        if (task != null && task.isFile()) {
            long size = task.length();
            if (size == 0 || size > 64L*1024*1024)
                throw new IOException("请更换或移除无效的 " + task);
            try (FileInputStream input = new FileInputStream(task)) {
                options.setModelAssetBuffer(input.getChannel().map(FileChannel.MapMode.READ_ONLY, 0, size));
            }
        } else {
            options.setModelAssetPath(TASK_ASSET);
        }
        landmarker = FaceLandmarker.createFromOptions(app, FaceLandmarker.FaceLandmarkerOptions.builder()
            .setBaseOptions(options.build()).setNumFaces(1).setRunningMode(RunningMode.LIVE_STREAM)
            .setOutputFaceBlendshapes(true).setOutputFacialTransformationMatrixes(true)
            .setResultListener(this::onResult)
            .setErrorListener(e -> {
                Log.w("OBS-face", "FaceLandmarker inference failed", e);
                failure = "面捕推理异常，请返回 OBS 重试";
            })
            .build());
        current = this;
    }

    private static float gaze(List<NormalizedLandmark> p, int iris, int a, int b, boolean horizontal) {
        NormalizedLandmark l = p.get(a), r = p.get(b), c = p.get(iris);
        float dx = r.x()-l.x(), dy = r.y()-l.y();
        float x = c.x()-(l.x()+r.x())*.5f, y = c.y()-(l.y()+r.y())*.5f;
        return (horizontal ? x*dx + y*dy : x*dy - y*dx) / Math.max(.00001f, dx*dx+dy*dy);
    }

    private void onResult(FaceLandmarkerResult result, MPImage output) {
        try {
            if (!active() || result.timestampMs() != submitted || result.timestampMs() <= lastResult) return;
            if (result.faceLandmarks().isEmpty()) {
                state = "未检测到人脸，请正对前摄";
                return;
            }
            if (result.faceLandmarks().get(0).size() < 478
                || !result.faceBlendshapes().isPresent() || result.faceBlendshapes().get().isEmpty()
                || !result.facialTransformationMatrixes().isPresent()
                || result.facialTransformationMatrixes().get().isEmpty()) {
                failure = "面捕模型缺少关键点、表情或姿态数据";
                return;
            }
            float[] m = result.facialTransformationMatrixes().get().get(0);
            if (m.length != 16) return;
            // Column-major transform. Camera2 buffers are not selfie-mirrored.
            float[] v = new float[FaceSignals.N];
            v[0] = (float)Math.toDegrees(Math.atan2(-m[2], Math.hypot(m[0],m[1])));
            v[1] = (float)-Math.toDegrees(Math.atan2(m[6],m[10]));
            v[2] = (float)Math.toDegrees(Math.atan2(m[1],m[0]));
            for (Category c : result.faceBlendshapes().get().get(0)) {
                switch (c.categoryName()) {
                    case "eyeBlinkLeft": v[3] = c.score(); break;
                    case "eyeBlinkRight": v[4] = c.score(); break;
                    case "jawOpen": v[5] = c.score(); break;
                    case "mouthSmileLeft": case "mouthSmileRight": v[6] += .5f*c.score(); break;
                    case "browOuterUpLeft": v[9] += c.score(); break;
                    case "browDownLeft": v[9] -= c.score(); break;
                    case "browOuterUpRight": v[10] += c.score(); break;
                    case "browDownRight": v[10] -= c.score(); break;
                }
            }
            List<NormalizedLandmark> p = result.faceLandmarks().get(0);
            for (int i = 0; i < 2; i++)
                v[7+i] = .5f*(gaze(p,468,33,133,i==0)+gaze(p,473,362,263,i==0));
            long now = SystemClock.elapsedRealtime();
            if (now - submitted > 300) {
                state = "面捕推理延迟过高";
                return;
            }
            String save = signals.accept(submitted, v);
            if (save != null && active()) prefs.edit().putString(key, save).apply();
            state = signals.status();
            lastResult = submitted;
            if (now-logged >= 5000) {
                Log.i("OBS-face", "session="+session+" resultMs="+now+" latencyMs="+(now-submitted));
                logged = now;
            }
        } finally {
            if (output != null && output != inFlight.get()) output.close();
            releaseInput();
        }
    }

    private void releaseInput() {
        MPImage input = inFlight.getAndSet(null);
        if (input != null) input.close();
    }

    private static int clip(int v) { return Math.min(255, Math.max(0, v >> 8)); }

    // Copy all planes before the camera owner closes Image. Support both planar and interleaved UV.
    public void analyze(Image image, int rotationDegrees, long elapsedMs) {
        if (failure != null) throw new IllegalStateException(failure);
        if (inFlight.get() != null) {
            if (elapsedMs-submitted > 5000) throw new IllegalStateException("面捕推理超时");
            return;
        }
        if (!active() || elapsedMs <= submitted) return;
        int w = image.getWidth(), h = image.getHeight();
        if (pixels == null || pixels.length != w*h) pixels = new int[w*h];
        Image.Plane[] planes = image.getPlanes();
        ByteBuffer y = planes[0].getBuffer().slice(), u = planes[1].getBuffer().slice(), v = planes[2].getBuffer().slice();
        int us = planes[1].getPixelStride(), vs = planes[2].getPixelStride();
        for (int row = 0; row < h; ++row) {
            int yi = row*planes[0].getRowStride();
            int ui = (row/2)*planes[1].getRowStride(), vi = (row/2)*planes[2].getRowStride();
            for (int col = 0; col < w; ++col) {
                int l = 298*((y.get(yi+col)&255)-16)+128;
                int a = (u.get(ui+col/2*us)&255)-128, b = (v.get(vi+col/2*vs)&255)-128;
                pixels[row*w+col] = 0xff000000 | clip(l+409*b)<<16 | clip(l-100*a-208*b)<<8 | clip(l+516*a);
            }
        }
        MPImage input = new BitmapImageBuilder(Bitmap.createBitmap(pixels,w,h,Bitmap.Config.ARGB_8888)).build();
        submitted = elapsedMs;
        inFlight.set(input);
        landmarker.detectAsync(input, ImageProcessingOptions.builder().setRotationDegrees(rotationDegrees).build(), elapsedMs);
    }

    @Override public void close() {
        if (current == this) current = null;
        try { landmarker.close(); } finally { releaseInput(); }
    }
}
