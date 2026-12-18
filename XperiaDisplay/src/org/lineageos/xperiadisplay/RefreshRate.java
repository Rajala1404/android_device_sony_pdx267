/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.xperiadisplay;

import android.content.ContentResolver;
import android.content.Context;
import android.content.res.Resources;
import android.hardware.display.DisplayManager;
import android.provider.Settings;
import android.util.Log;
import android.view.Display;

import java.util.Collections;
import java.util.TreeSet;

/** The refresh rate settings that DisplayBooster sets on stock. */
final class RefreshRate {
    private static final String TAG = "XperiaDisplay";

    /**
     * Default minimum refresh rate. Stock's DisplayBooster sets 30 Hz. Without the frame
     * rate hints of Qualcomm's composer extension, gestures that start from a refresh rate
     * this far below 120 Hz begin with a hitch, so this uses 60 Hz.
     */
    static final float DEFAULT_MIN_REFRESH_RATE = 60f;

    /** Peak refresh rate with High refresh rate off, as DisplayBooster's USER_SETTING_OFF. */
    private static final float STANDARD_REFRESH_RATE = 60f;

    private RefreshRate() {}

    /** Sets the default minimum refresh rate for a user who has none. */
    static void applyDefaults(Context context, int userId) {
        ContentResolver resolver = context.getContentResolver();
        if (Settings.System.getStringForUser(resolver, Settings.System.MIN_REFRESH_RATE,
                userId) != null) {
            return;
        }
        Settings.System.putFloatForUser(resolver, Settings.System.MIN_REFRESH_RATE,
                DEFAULT_MIN_REFRESH_RATE, userId);
        Log.i(TAG, "Set the minimum refresh rate of user " + userId + " to "
                + DEFAULT_MIN_REFRESH_RATE);
    }

    /** Refresh rates of the built-in display at its current resolution, highest first. */
    static int[] getSupportedRefreshRates(Context context) {
        Display display = context.getSystemService(DisplayManager.class)
                .getDisplay(Display.DEFAULT_DISPLAY);
        TreeSet<Integer> rates = new TreeSet<>(Collections.reverseOrder());
        if (display != null) {
            Display.Mode current = display.getMode();
            for (Display.Mode mode : display.getSupportedModes()) {
                if (mode.getPhysicalWidth() == current.getPhysicalWidth()
                        && mode.getPhysicalHeight() == current.getPhysicalHeight()) {
                    rates.add(Math.round(mode.getRefreshRate()));
                }
            }
        }
        int[] result = new int[rates.size()];
        int i = 0;
        for (int rate : rates) {
            result[i++] = rate;
        }
        return result;
    }

    static boolean isHighRefreshRateEnabled(Context context) {
        float peak = Settings.System.getFloat(context.getContentResolver(),
                Settings.System.PEAK_REFRESH_RATE, getDefaultPeakRefreshRate());
        return peak > STANDARD_REFRESH_RATE;
    }

    static void setHighRefreshRate(Context context, boolean enabled) {
        float peak = STANDARD_REFRESH_RATE;
        if (enabled) {
            int[] rates = getSupportedRefreshRates(context);
            peak = rates.length > 0 ? rates[0] : Float.POSITIVE_INFINITY;
        }
        Settings.System.putFloat(context.getContentResolver(), Settings.System.PEAK_REFRESH_RATE,
                peak);
    }

    /** The minimum refresh rate; 0 if unset, which the framework treats as no minimum. */
    static float getMinRefreshRate(Context context) {
        return Settings.System.getFloat(context.getContentResolver(),
                Settings.System.MIN_REFRESH_RATE, 0f);
    }

    static void setMinRefreshRate(Context context, float rate) {
        Settings.System.putFloat(context.getContentResolver(), Settings.System.MIN_REFRESH_RATE,
                rate);
    }

    /** DisplayModeDirector's default when the peak refresh rate is unset. */
    private static float getDefaultPeakRefreshRate() {
        int peak = Resources.getSystem().getInteger(
                com.android.internal.R.integer.config_defaultPeakRefreshRate);
        return peak > 0 ? peak : Float.POSITIVE_INFINITY;
    }
}
