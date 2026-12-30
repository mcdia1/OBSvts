/* SPDX-License-Identifier: GPL-2.0-or-later */
package com.obsproject.studio;

import java.util.Arrays;

// All times are synthetic elapsed milliseconds. No camera, model files or wall-clock sleeps.
public final class FaceSignalsTest {
    private static final float[] REST = {4, -1, 2, .1f, .12f, .2f, .05f, .01f, .02f, .03f, .01f};
    private static final float[] NEUTRAL = {0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0};

    private static void close(float actual, float expected) {
        assert Math.abs(actual - expected) < .0001f : actual + " != " + expected;
    }

    private static void checkVector(float[] actual, float[] expected) {
        assert actual != null && actual.length == expected.length;
        for (int i = 0; i < actual.length; ++i) close(actual[i], expected[i]);
    }

    private static void tracking() {
        FaceSignals signals = new FaceSignals(false, null);
        assert signals.latest(0) == null;
        float[] extreme = {90, -90, 60, 2, -1, 2, -2, -.8f, .8f, -2, 2};
        assert signals.accept(100, extreme) == null;
        float[] first = signals.latest(100);
        // Blinks must move toward their target faster than head rotation.
        assert first[0] > 0 && first[0] < 1 && 1 - first[3] > first[0];
        assert first[4] == 1 && first[6] == 0;
        for (int time = 200; time <= 1100; time += 100) signals.accept(time, extreme);
        float[] expected = {1, -1, 1, 0, 1, 1, 0, -1, 1, -1, 1};
        checkVector(signals.latest(1100), expected);
        // Callers cannot mutate the stored sample.
        Arrays.fill(signals.latest(1100), 50);
        signals.accept(1100, NEUTRAL);
        signals.accept(1099, NEUTRAL);
        signals.accept(1150, new float[FaceSignals.N - 1]);
        for (float value : new float[]{Float.NaN, Float.POSITIVE_INFINITY, Float.NEGATIVE_INFINITY}) {
            float[] invalid = new float[FaceSignals.N];
            invalid[FaceSignals.N - 1] = value;
            signals.accept(1200, invalid);
        }
        assert signals.latest(1099) == null;
        checkVector(signals.latest(1100), expected);
        checkVector(signals.latest(1400), expected); // hold for 300 ms
        float[] halfway = signals.latest(1650);
        for (int i = 0; i < expected.length; ++i) close(halfway[i], (expected[i] + NEUTRAL[i]) / 2f);
        assert signals.latest(1899) != null && signals.latest(1900) == null;
        signals.accept(2100, extreme);
        float[] recovered = signals.latest(2100);
        assert recovered[0] > 0 && recovered[0] < 1;
        assert recovered[3] > 0 && recovered[3] < 1;
    }

    private static final class Session {
        final FaceSignals signals = new FaceSignals(true, null);
        long time;

        String feed(float[] raw, int count) {
            String result = null;
            for (int i = 0; i < count; ++i) {
                assert result == null : "saved before the final sample";
                result = signals.accept(time, raw);
                time += 100;
            }
            return result;
        }

        void reject(float[] raw) {
            String before = signals.status();
            assert feed(raw, 8) == null;
            assert signals.status().equals(before);
        }
    }

    private static String calibrate(int direction) {
        Session s = new Session();
        String first = s.signals.status();
        assert s.feed(REST, 20) == null;
        assert first.equals(s.signals.status());
        s.time += 500; // A gap must restart the collection period.
        assert s.feed(REST, 10) == null;
        float[] outlier = REST.clone();
        outlier[0] += 70;
        assert s.feed(outlier, 1) == null;
        assert s.feed(REST, 9) == null;
        assert first.equals(s.signals.status());
        assert s.feed(REST, 1) == null;
        assert !first.equals(s.signals.status());

        float[] blink = REST.clone();
        blink[3] += .7f;
        s.reject(blink); // One eye only.
        blink[4] += .83f;
        assert s.feed(blink, 8) == null;

        float[] jaw = REST.clone();
        jaw[5] += .1f;
        s.reject(jaw);
        jaw[5] += .45f;
        assert s.feed(jaw, 8) == null;

        float[] turn = REST.clone();
        turn[0] += direction * 9;
        s.reject(turn);
        turn[0] = REST[0] + direction * 24;
        assert s.feed(turn, 8) == null;
        s.reject(turn); // Second turn has to go the other way.
        turn[0] = REST[0] - direction * 36;
        String saved = s.feed(turn, 8);
        assert saved != null;
        assert s.feed(REST, 30) == null; // A session saves only once.
        return saved;
    }

    private static void roundTrip() {
        String saved = calibrate(1);
        assert saved.equals(calibrate(-1));
        FaceSignals restored = new FaceSignals(false, saved);
        restored.accept(0, REST);
        checkVector(restored.latest(0), NEUTRAL);
        float[] raw = REST.clone();
        raw[0] += 15; // Half the average of the two measured turn magnitudes.
        raw[3] += .35f;
        raw[4] += .83f;
        raw[5] += .275f;
        raw[6] += .425f;
        for (int time = 100; time <= 1500; time += 100) assert restored.accept(time, raw) == null;
        checkVector(restored.latest(1500), new float[]{.5f, 0, 0, .5f, 0, .5f, .5f, 0, 0, 0, 0});
    }

    private static float[] firstSample(String saved) {
        FaceSignals signals = new FaceSignals(false, saved);
        signals.accept(0, REST);
        return signals.latest(0);
    }

    private static void corruptSettings() {
        float[] defaults = firstSample(null);
        String valid = calibrate(1);
        checkVector(firstSample(""), defaults);
        checkVector(firstSample("1,2,3"), defaults);
        checkVector(firstSample(valid + "1"), defaults);
        for (String bad : new String[]{"", "text", "NaN", "Infinity", "-Infinity", "1e100", "0", "-1"}) {
            String[] values = valid.split(",");
            // An error in the last range must discard even the preceding valid fields.
            values[values.length - 1] = bad;
            checkVector(firstSample(String.join(",", values)), defaults);
        }
        String[] values = valid.split(",");
        values[2] = "NaN";
        checkVector(firstSample(String.join(",", values)), defaults);
    }

    public static void main(String[] args) {
        if (!FaceSignalsTest.class.desiredAssertionStatus()) throw new IllegalStateException("Run with java -ea");
        assert FaceSignals.N == REST.length;
        tracking();
        roundTrip();
        corruptSettings();
        System.out.println("PASS FaceSignals: tracking, stale samples, recovery, calibration, restore, corrupt settings");
    }
}
