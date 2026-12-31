/* SPDX-License-Identifier: GPL-2.0-or-later */
package com.obsproject.studio;

import android.app.Activity;
import android.content.Context;
import android.graphics.ImageFormat;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.params.StreamConfigurationMap;
import android.hardware.display.DisplayManager;
import android.media.Image;
import android.media.ImageReader;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.SystemClock;
import android.util.Log;
import android.util.Range;
import android.util.Size;
import android.view.Display;

/**
 * Private Camera2 analysis sink. No Activity, preview surface or OBS video source owns a frame.
 * Session transitions share the service lock. The worker owns the reader, analyzer and camera
 * handle, including teardown, so close never races an Image being consumed.
 */
public final class ObsFaceCapture {
    private static final String TAG = "OBS-face";
    private static volatile ObsFaceCapture current;
    private static volatile String lastError = "";
    private static long generation;
    // Reuse the queue during immediate model/calibration changes. Cleanup of the old
    // reader and delegate must finish before a replacement opens the same lens.
    private static HandlerThread thread;
    private static int workerUsers;

    private final long id = ++generation;
    private final Context app;
    private final boolean diagnostic;
    private final int width, height, fps;
    private volatile boolean recording;
    private final Handler worker;
    private final DisplayManager displays;
    private volatile String progress = "正在启动前台相机服务";
    private volatile String serviceType = "<pending>";
    private boolean promoted;
    private boolean conflictReported;
    private ImageReader reader;
    private ObsFaceAnalyzer analyzer;
    private long cameraId;
    private int sensorDegrees;
    private long frames, sensorNs, nextAnalysisNs, lastFrameMs;

    private ObsFaceCapture(Context app, boolean diagnostic, boolean balanced) {
        this.app = app;
        this.diagnostic = diagnostic;
        width = balanced ? 640 : 320;
        height = balanced ? 480 : 240;
        fps = balanced ? 20 : 15;
        displays = app.getSystemService(DisplayManager.class);
        if (workerUsers++ == 0) {
            thread = new HandlerThread("ObsFaceAnalysis");
            thread.start();
        }
        worker = new Handler(thread.getLooper());
    }

    /** True means accepted. Read status() for first-frame progress or an asynchronous failure. */
    public static boolean start(Activity activity, boolean diagnostic, boolean balanced) {
        synchronized (ObsForegroundService.class) {
            if (current != null)
                return current.diagnostic == diagnostic;
            if (activity == null || activity.isFinishing() || activity.isDestroyed()
                    || !ObsForegroundService.isAppInForeground()) {
                lastError = "请返回 OBS 前台启动面捕";
                return false;
            }
            if (!ObsPermissionHost.hasCameraPermission(activity)) {
                lastError = ObsPermissionHost.requestCamera(activity) < 0
                        ? "请在系统设置中允许相机权限" : "请允许相机权限后再次启动";
                return false;
            }
            lastError = "";
            ObsFaceCapture session = new ObsFaceCapture(activity.getApplicationContext(), diagnostic, balanced);
            current = session;
            if (!ObsForegroundService.acquireFaceForeground(session.app, session.id)) {
                session.finish("前台服务不可用或正在关闭，请返回 OBS 重试");
                return false;
            }
            session.worker.postDelayed(() -> {
                if (!session.promoted) session.finish("相机前台服务启动超时");
            }, 10_000);
            return true;
        }
    }

    public static boolean isActive() { return current != null; }

    public static long sessionId() {
        ObsFaceCapture session = current;
        return session == null ? 0 : session.id;
    }

    public static String status() {
        ObsFaceCapture session = current;
        return session == null ? lastError : session.progress;
    }

    public static void stop() {
        ObsFaceCapture session = current;
        if (session != null) session.finish("");
    }

    static boolean isDiagnostic() {
        ObsFaceCapture session = current;
        return session != null && session.diagnostic;
    }

    public static void setRecording(boolean enabled) {
        ObsFaceCapture session = current;
        if (session != null && !session.diagnostic) session.recording = enabled;
    }

    static void projectionEnded() {
        ObsFaceCapture session = current;
        if (session != null && session.recording) session.finish("屏幕捕获已结束");
    }

    static void visibilityChanged(boolean active) {
        ObsFaceCapture session = current;
        if (session != null)
            Log.i(TAG, "visibility session=" + session.id + " ui=" + active
                    + " nowMs=" + SystemClock.elapsedRealtime());
    }

    static void reportConflict() {
        ObsFaceCapture session = current;
        if (session != null && !session.conflictReported) {
            // Called only on ObsCameraHost's owner queue. Avoid repeated notices on native retries.
            session.conflictReported = true;
            ObsForegroundService.postBackgroundAlert(session.app, "OBS", "该摄像头模式无法与面捕共享，请尝试普通 SDR 模式或停止面捕");
        }
    }

    static void foregroundChanged(long id, boolean ready, String type) {
        ObsFaceCapture session = current;
        if (session == null || session.id != id) return;
        if (!ready) {
            session.finish("未取得前台相机权限，请返回 OBS 重试");
            return;
        }
        session.serviceType = type;
        session.worker.post(() -> {
            if (current != session || session.promoted) return;
            session.promoted = true;
            session.open();
        });
    }

    private void open() {
        progress = "正在启动前摄";
        try {
            CameraManager manager = app.getSystemService(CameraManager.class);
            for (String lens : manager.getCameraIdList()) {
                CameraCharacteristics info = manager.getCameraCharacteristics(lens);
                if (!Integer.valueOf(CameraCharacteristics.LENS_FACING_FRONT).equals(
                        info.get(CameraCharacteristics.LENS_FACING))) continue;
                StreamConfigurationMap map = info.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
                if (map == null) continue;
                Size[] sizes = map.getOutputSizes(ImageFormat.YUV_420_888);
                if (sizes == null || sizes.length == 0) continue;
                Size size = sizes[0];
                for (Size option : sizes)
                    if (distance(option) < distance(size)) size = option;
                Range<Integer>[] ranges = info.get(CameraCharacteristics.CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES);
                Range<Integer> range = null;
                if (ranges != null)
                    for (Range<Integer> candidate : ranges)
                        if (range == null || cost(candidate) < cost(range)) range = candidate;
                sensorDegrees = info.get(CameraCharacteristics.SENSOR_ORIENTATION);
                if (!diagnostic) analyzer = new ObsFaceAnalyzer(app, id);
                if (current != this) return;
                reader = ImageReader.newInstance(size.getWidth(), size.getHeight(), ImageFormat.YUV_420_888, 3);
                reader.setOnImageAvailableListener(this::onImage, worker);
                cameraId = ObsCameraHost.startAnalysis(app, lens, reader.getSurface(),
                        range == null ? 0 : range.getLower(), range == null ? 0 : range.getUpper(),
                        reason -> worker.post(() -> finish("前摄不可用，请检查相机占用及权限：" + reason)));
                if (cameraId == 0) {
                    finish("无法创建前摄分析会话");
                    return;
                }
                lastFrameMs = SystemClock.elapsedRealtime();
                Log.i(TAG, "open session=" + id + " diagnostic=" + diagnostic + " size=" + size
                        + " fps=" + range + " fgs=" + serviceType + " api=" + Build.VERSION.SDK_INT);
                worker.postDelayed(this::checkFrames, 2000);
                return;
            }
            finish("未找到支持 YUV 分析的前摄");
        } catch (Exception | LinkageError | OutOfMemoryError e) {
            finish("面捕启动失败：" + e.getMessage());
        }
    }

    private int distance(Size size) {
        return Math.abs(width - size.getWidth()) + Math.abs(height - size.getHeight());
    }

    private int cost(Range<Integer> range) {
        // Prefer a narrow range at the target, then a higher rate which can be throttled.
        int delta = range.getUpper() - fps;
        return Math.abs(delta) * (delta < 0 ? 200 : 100) + range.getUpper() - range.getLower();
    }

    private void onImage(ImageReader source) {
        if (current != this) return;
        try (Image image = source.acquireLatestImage()) {
            if (image == null || image.getTimestamp() <= sensorNs) return;
            sensorNs = image.getTimestamp();
            lastFrameMs = SystemClock.elapsedRealtime();
            frames++;
            if (frames == 1) updateProgress();
            if (diagnostic || sensorNs < nextAnalysisNs) return;
            long interval = 1_000_000_000L / fps;
            nextAnalysisNs = Math.max(nextAnalysisNs + interval, sensorNs + interval / 2);
            Display display = displays.getDisplay(Display.DEFAULT_DISPLAY);
            int rotation = display == null ? 0 : display.getRotation() * 90;
            // Front-facing sensor: compensate display rotation without swapping anatomical sides.
            analyzer.analyze(image, (sensorDegrees + rotation) % 360, lastFrameMs);
        } catch (Exception | LinkageError | OutOfMemoryError e) {
            finish("面捕分析失败：" + e.getMessage());
        }
    }

    private void checkFrames() {
        if (current != this) return;
        if (SystemClock.elapsedRealtime() - lastFrameMs >= (frames == 0 ? 10_000 : 5_000)) {
            finish("未收到新的前摄帧，请返回 OBS 检查相机权限及系统隐私开关");
            return;
        }
        report();
        worker.postDelayed(this::checkFrames, 2000);
    }

    private void updateProgress() {
        progress = "前摄 " + reader.getWidth() + "×" + reader.getHeight() + " · " + frames + " 帧";
    }

    private void report() {
        if (frames > 0) updateProgress();
        Log.i(TAG, "sample session=" + id + " ui=" + ObsForegroundService.isAppInForeground()
                + " fgs=" + serviceType + " frames=" + frames + " sensorNs=" + sensorNs
                + " lastMs=" + lastFrameMs + " nowMs=" + SystemClock.elapsedRealtime());
    }

    private void finish(String reason) {
        synchronized (ObsForegroundService.class) {
            if (current != this) return;
            lastError = reason;
            current = null; // Invalidate late inference results before scheduling any resource release.
            worker.postAtFrontOfQueue(() -> cleanup(reason));
        }
    }

    private void cleanup(String reason) {
        // Always release both resources, even if Camera2 fails during teardown.
        try (ObsFaceAnalyzer engine = analyzer; ImageReader images = reader) {
            ObsCameraHost.stop(cameraId, "face analysis");
        } catch (Exception | LinkageError e) {
            Log.w(TAG, "analysis cleanup failed", e);
        } finally {
            synchronized (ObsForegroundService.class) {
                if (--workerUsers == 0) {
                    thread.quit();
                    thread = null;
                }
                ObsForegroundService.releaseFaceForeground(app, id);
            }
        }
        Log.i(TAG, "stop session=" + id + " frames=" + frames + " sensorNs=" + sensorNs + " reason=" + reason);
        if (!reason.isEmpty() && !ObsForegroundService.isAppInForeground())
            ObsForegroundService.postBackgroundAlert(app, "OBS", reason);
    }
}
