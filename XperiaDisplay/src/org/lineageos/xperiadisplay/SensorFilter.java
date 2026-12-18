/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.xperiadisplay;

import android.util.Log;
import android.util.Xml;

import org.xmlpull.v1.XmlPullParser;
import org.xmlpull.v1.XmlPullParserException;

import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.List;

/**
 * DisplayBooster's IIR filter for the ambient light it passes to Sony's display HAL, with the
 * parameters of the Iir section of /vendor/etc/adaptive_color_config.xml.
 */
final class SensorFilter {
    private static final String TAG = "XperiaDisplay";

    // DisplayBooster's defaults for values the file leaves out
    private static final int DEFAULT_INTERVAL_MS = 100;
    private static final float DEFAULT_THRESHOLD = 0.05f;
    private static final float DEFAULT_ALPHA = 0.7f;

    private final List<Float> mLux = new ArrayList<>();
    private final List<Float> mAlpha = new ArrayList<>();
    private int mIntervalMs = DEFAULT_INTERVAL_MS;
    private float mThreshold = DEFAULT_THRESHOLD;

    static SensorFilter load(String path) {
        SensorFilter filter = new SensorFilter();
        try (InputStream in = new FileInputStream(path)) {
            XmlPullParser parser = Xml.newPullParser();
            parser.setInput(in, null);
            filter.parse(parser);
        } catch (IOException | XmlPullParserException | NumberFormatException e) {
            Log.w(TAG, "Failed to read the light sensor filter from " + path, e);
            filter.mLux.clear();
            filter.mAlpha.clear();
        }
        return filter;
    }

    private void parse(XmlPullParser parser) throws IOException, XmlPullParserException {
        boolean inIir = false;
        boolean inAlpha = false;
        Float lux = null;
        Float alpha = null;
        for (int type = parser.getEventType(); type != XmlPullParser.END_DOCUMENT;
                type = parser.next()) {
            String name = parser.getName();
            if (type == XmlPullParser.START_TAG) {
                if ("Iir".equals(name)) {
                    inIir = true;
                } else if (!inIir) {
                    continue;
                } else if ("Alpha".equals(name)) {
                    inAlpha = true;
                } else if ("Interval".equals(name)) {
                    mIntervalMs = Integer.parseInt(parser.nextText().trim());
                } else if ("Threshold".equals(name)) {
                    mThreshold = Math.abs(Float.parseFloat(parser.nextText().trim()));
                } else if (inAlpha && "lux".equals(name)) {
                    lux = Float.parseFloat(parser.nextText().trim());
                } else if (inAlpha && "value".equals(name)) {
                    alpha = Float.parseFloat(parser.nextText().trim());
                }
            } else if (type == XmlPullParser.END_TAG) {
                if ("Iir".equals(name)) {
                    inIir = false;
                } else if ("Alpha".equals(name)) {
                    inAlpha = false;
                } else if (inAlpha && "presets".equals(name) && lux != null && alpha != null) {
                    mLux.add(lux);
                    mAlpha.add(alpha);
                    lux = null;
                    alpha = null;
                }
            }
        }
    }

    int getIntervalMs() {
        return mIntervalMs;
    }

    float getThreshold() {
        return mThreshold;
    }

    /** The filter coefficient for a lux value, interpolated between the presets. */
    float getAlpha(float lux) {
        int count = mLux.size();
        if (count == 0) {
            return DEFAULT_ALPHA;
        }
        if (lux <= mLux.get(0)) {
            return mAlpha.get(0);
        }
        if (lux >= mLux.get(count - 1)) {
            return mAlpha.get(count - 1);
        }
        for (int i = 1; i < count; i++) {
            float high = mLux.get(i);
            if (lux < high) {
                float low = mLux.get(i - 1);
                float alphaLow = mAlpha.get(i - 1);
                return alphaLow + (mAlpha.get(i) - alphaLow) / (high - low) * (lux - low);
            }
        }
        return mAlpha.get(count - 1);
    }
}
