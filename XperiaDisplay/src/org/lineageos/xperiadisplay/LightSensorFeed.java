/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.xperiadisplay;

import android.content.Context;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.os.Handler;
import android.util.Log;

import java.io.File;
import java.util.Arrays;

/**
 * Passes the ambient light to Sony's display HAL, as DisplayBooster's SensorMonitor does. The
 * HAL uses it for tone mapping in sunlight, its backlight boost, Real-time HDR drive and
 * adaptive color.
 */
final class LightSensorFeed {
    private static final String TAG = "XperiaDisplay";

    /** jp.co.sony.mc.sensor.combined_light: six raw channels of Sony's light sensor */
    private static final int TYPE_COMBINED_LIGHT = 33171104;
    private static final int COMBINED_LIGHT_VALUES = 6;
    private static final String ADAPTIVE_COLOR_CONFIG = "/vendor/etc/adaptive_color_config.xml";

    private final Handler mHandler;
    private final SemcDisplay mSemcDisplay;
    private final SensorManager mSensorManager;
    private final Sensor mSensor;
    private final boolean mCombined;
    /** Whether the HAL takes the values array rather than a single lux value */
    private final boolean mMultipleValues;
    /** Index of the filtered lux value in the array */
    private final int mFilteredIndex;
    /** Sensor channels, then the filtered lux value, as DisplayBooster passes them */
    private final float[] mValues = new float[COMBINED_LIGHT_VALUES + 1];
    private final SensorFilter mFilter;

    private boolean mEnabled;
    private float mLuxIn;
    private float mLuxOut;
    private float mLuxNotified;
    private boolean mInitialIir;

    private final SensorEventListener mListener = new SensorEventListener() {
        @Override
        public void onSensorChanged(SensorEvent event) {
            if (!mMultipleValues) {
                mSemcDisplay.notifyAmbientLightValue(event.values[0]);
                return;
            }
            if (mCombined) {
                int count = Math.min(COMBINED_LIGHT_VALUES, event.values.length);
                System.arraycopy(event.values, 0, mValues, 0, count);
                // DisplayBooster filters the sum of the second and the sixth channel
                if (event.values.length >= COMBINED_LIGHT_VALUES) {
                    mLuxIn = event.values[1] + event.values[5];
                }
            } else {
                mValues[0] = event.values[0];
                mLuxIn = event.values[0];
            }
            mSemcDisplay.notifyAmbientLightValues(mValues);
        }

        @Override
        public void onAccuracyChanged(Sensor sensor, int accuracy) {}
    };

    private final Runnable mFilterTask = new Runnable() {
        @Override
        public void run() {
            if (mLuxIn >= 0) {
                float alpha = mFilter.getAlpha(mLuxIn);
                if (mInitialIir) {
                    mLuxOut = mLuxIn;
                    mInitialIir = false;
                }
                mLuxOut = mLuxOut * alpha + (1f - alpha) * mLuxIn;
                float threshold = mFilter.getThreshold();
                if (mLuxNotified < 0 || mLuxOut <= mLuxNotified * (1f - threshold)
                        || mLuxOut >= mLuxNotified * (1f + threshold)) {
                    mValues[mFilteredIndex] = mLuxOut;
                    mSemcDisplay.notifyAmbientLightValues(mValues);
                    mLuxNotified = mLuxOut;
                }
            }
            mHandler.postDelayed(this, mFilter.getIntervalMs());
        }
    };

    LightSensorFeed(Context context, Handler handler, SemcDisplay semcDisplay) {
        mHandler = handler;
        mSemcDisplay = semcDisplay;
        mSensorManager = context.getSystemService(SensorManager.class);
        Sensor combined = mSensorManager.getDefaultSensor(TYPE_COMBINED_LIGHT);
        mCombined = combined != null;
        mSensor = mCombined ? combined : mSensorManager.getDefaultSensor(Sensor.TYPE_LIGHT);
        boolean adaptiveColor = new File(ADAPTIVE_COLOR_CONFIG).exists();
        mMultipleValues = mCombined || adaptiveColor;
        mFilteredIndex = adaptiveColor ? (mCombined ? COMBINED_LIGHT_VALUES : 1) : 0;
        mFilter = SensorFilter.load(ADAPTIVE_COLOR_CONFIG);
        Arrays.fill(mValues, -1f);
        Log.i(TAG, "Light sensor: " + (mCombined ? "combined" : "standard")
                + ", filter interval " + mFilter.getIntervalMs() + " ms");
    }

    void setEnabled(boolean enabled) {
        if (enabled == mEnabled || mSensor == null) {
            return;
        }
        mEnabled = enabled;
        if (enabled) {
            mLuxIn = -1f;
            mLuxOut = 0f;
            mLuxNotified = -1f;
            mInitialIir = true;
            mSensorManager.registerListener(mListener, mSensor, SensorManager.SENSOR_DELAY_NORMAL,
                    mHandler);
            mHandler.postDelayed(mFilterTask, mFilter.getIntervalMs());
        } else {
            mSensorManager.unregisterListener(mListener);
            mHandler.removeCallbacks(mFilterTask);
        }
    }
}
