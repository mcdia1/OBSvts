/* SPDX-License-Identifier: GPL-2.0-or-later */
package com.obsproject.studio;

import java.util.Arrays;
import java.util.ArrayList;

// Channels match Live2DRenderer.hpp. All times use elapsedRealtime, in milliseconds.
final class FaceSignals {
    static final int N = 11;
    private static final String[] STEPS = {"正视镜头，保持两秒", "闭上双眼", "张大嘴", "向一侧转头", "转向另一侧"};
    private final ArrayList<float[]> samples = new ArrayList<>();
    private final float[] smooth = new float[N];
    private final float[] center = new float[N];
    private final float[] range = {30, 30, 30, 1, 1, .75f, .85f, .2f, .2f, .65f, .65f};
    private int step;
    private long start = -1, last = -1;
    private float firstTurn;

    FaceSignals(boolean calibrating, String saved) {
        step = calibrating ? 0 : -1;
        if (!calibrating && saved != null) {
            String[] values = saved.split(",");
            if (values.length != 2*N) return;
            float[] parsed = new float[2*N];
            try {
                for (int i = 0; i < parsed.length; ++i) {
                    parsed[i] = Float.parseFloat(values[i]);
                    if (!Float.isFinite(parsed[i]) || (i >= N && parsed[i] <= 0)) return;
                }
            } catch (NumberFormatException ignored) {
                return;
            }
            System.arraycopy(parsed, 0, center, 0, N);
            System.arraycopy(parsed, N, range, 0, N);
        }
    }

    synchronized String status() {
        return step == -1 ? "追踪中" : step == STEPS.length ? "校准完成，已保存" : STEPS[step];
    }

    private boolean calibrate(long time, float[] raw) {
        if (step < 0 || step >= STEPS.length) return false;
        if (start < 0 || time - last > 350) {
            start = time;
            samples.clear();
        }
        samples.add(raw.clone());
        if (time - start < (step == 0 ? 2000 : 700) || samples.size() < 5) return false;
        float[] mid = new float[N];
        float[] values = new float[samples.size()];
        for (int i = 0; i < N; i++) {
            for (int k = 0; k < values.length; k++) values[k] = samples.get(k)[i];
            Arrays.sort(values);
            mid[i] = values[values.length/2];
        }
        start = -1;
        switch (step) {
            case 0:
                System.arraycopy(mid, 0, center, 0, N);
                break;
            case 1:
                if (Math.min(mid[3]-center[3], mid[4]-center[4]) < .25f) return false;
                range[3] = mid[3]-center[3];
                range[4] = mid[4]-center[4];
                break;
            case 2:
                if (mid[5]-center[5] < .2f) return false;
                range[5] = mid[5]-center[5];
                break;
            case 3:
                firstTurn = mid[0]-center[0];
                if (Math.abs(firstTurn) < 10) return false;
                break;
            case 4:
                float turn = mid[0]-center[0];
                if (Math.abs(turn) < 10 || turn * firstTurn >= 0) return false;
                range[0] = (Math.abs(firstTurn)+Math.abs(turn)) * .5f;
                break;
        }
        return ++step == STEPS.length;
    }

    // Returns calibration only once, after valid samples for all five prompts.
    synchronized String accept(long time, float[] raw) {
        if (time <= last || raw.length != N) return null;
        for (float v : raw) if (!Float.isFinite(v)) return null;
        boolean done = calibrate(time, raw);
        long elapsed = last < 0 ? 40 : time - last;
        for (int i = 0; i < N; ++i) {
            boolean eye = i == 3 || i == 4;
            float v = Math.max(i >= 3 && i <= 6 ? 0 : -1, Math.min(1, (raw[i]-center[i])/range[i]));
            if (eye) v = 1-v;
            if (last < 0 || elapsed > 800) smooth[i] = eye ? 1 : 0;
            float alpha = 1 - (float)Math.exp(-Math.min(100, elapsed)/(eye ? 18f : 70f));
            smooth[i] += alpha * (v-smooth[i]);
        }
        last = time;
        if (!done) return null;
        StringBuilder out = new StringBuilder();
        for (float x : center) out.append(x).append(',');
        for (float x : range) out.append(x).append(',');
        return out.toString();
    }

    synchronized float[] latest(long now) {
        if (last < 0 || now < last || now-last >= 800) return null;
        float[] copy = smooth.clone();
        float weight = Math.min(1, (800-(now-last))/500f);
        for (int i = 0; i < N; ++i) {
            float neutral = i == 3 || i == 4 ? 1 : 0;
            copy[i] = neutral + (copy[i]-neutral)*weight;
        }
        return copy;
    }
}
