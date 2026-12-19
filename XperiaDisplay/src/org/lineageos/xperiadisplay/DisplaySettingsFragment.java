/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.xperiadisplay;

import android.content.Context;
import android.os.Bundle;

import androidx.preference.ListPreference;
import androidx.preference.Preference;
import androidx.preference.SwitchPreferenceCompat;

import com.android.settingslib.widget.SettingsBasePreferenceFragment;

public class DisplaySettingsFragment extends SettingsBasePreferenceFragment
        implements Preference.OnPreferenceChangeListener {
    private static final String KEY_HIGH_REFRESH_RATE = "high_refresh_rate";
    private static final String KEY_MIN_REFRESH_RATE = "min_refresh_rate";

    private SwitchPreferenceCompat mHighRefreshRate;
    private ListPreference mMinRefreshRate;
    private SwitchPreferenceCompat mAdaptiveColor;
    private SwitchPreferenceCompat mAutoCreatorMode;
    private int[] mRefreshRates;

    @Override
    public void onCreatePreferences(Bundle savedInstanceState, String rootKey) {
        // DisplayBooster reads the switches before the user unlocks the device
        getPreferenceManager().setStorageDeviceProtected();
        setPreferencesFromResource(R.xml.display_settings, rootKey);

        Context context = requireContext();
        mRefreshRates = RefreshRate.getSupportedRefreshRates(context);

        mHighRefreshRate = findPreference(KEY_HIGH_REFRESH_RATE);
        mHighRefreshRate.setOnPreferenceChangeListener(this);
        mAdaptiveColor = findPreference(DisplayBooster.KEY_ADAPTIVE_COLOR);
        if (!DisplayBooster.ADAPTIVE_COLOR_AVAILABLE) {
            // Shown off and disabled. setPersistent(false) keeps the stored choice.
            mAdaptiveColor.setPersistent(false);
            mAdaptiveColor.setChecked(false);
            mAdaptiveColor.setEnabled(false);
        }
        mAutoCreatorMode = findPreference(DisplayBooster.KEY_CAMERA_CREATOR_MODE);

        CharSequence[] entries = new CharSequence[mRefreshRates.length];
        CharSequence[] values = new CharSequence[mRefreshRates.length];
        for (int i = 0; i < mRefreshRates.length; i++) {
            entries[i] = getString(R.string.refresh_rate_value, mRefreshRates[i]);
            values[i] = Integer.toString(mRefreshRates[i]);
        }
        mMinRefreshRate = findPreference(KEY_MIN_REFRESH_RATE);
        mMinRefreshRate.setEntries(entries);
        mMinRefreshRate.setEntryValues(values);
        mMinRefreshRate.setOnPreferenceChangeListener(this);
        mMinRefreshRate.setVisible(mRefreshRates.length > 1);
    }

    @Override
    public void onResume() {
        super.onResume();
        Context context = requireContext();
        mHighRefreshRate.setChecked(RefreshRate.isHighRefreshRateEnabled(context));
        if (mRefreshRates.length > 0) {
            mMinRefreshRate.setValue(Integer.toString(
                    closestRefreshRate(RefreshRate.getMinRefreshRate(context))));
        }

        // As in Sony's settings: both do nothing while XperiaParts' Creator mode is on
        boolean creatorMode = DisplayBooster.isCreatorModeEnabled(context);
        if (DisplayBooster.ADAPTIVE_COLOR_AVAILABLE) {
            mAdaptiveColor.setEnabled(!creatorMode);
            mAdaptiveColor.setSummary(creatorMode
                    ? R.string.disabled_by_creator_mode : R.string.adaptive_color_summary);
        }
        mAutoCreatorMode.setEnabled(!creatorMode);
        mAutoCreatorMode.setSummary(creatorMode
                ? R.string.disabled_by_creator_mode : R.string.auto_creator_mode_summary);
    }

    @Override
    public boolean onPreferenceChange(Preference preference, Object newValue) {
        Context context = requireContext();
        if (preference == mHighRefreshRate) {
            RefreshRate.setHighRefreshRate(context, (Boolean) newValue);
            return true;
        }
        if (preference == mMinRefreshRate) {
            RefreshRate.setMinRefreshRate(context, Integer.parseInt((String) newValue));
            return true;
        }
        return false;
    }

    /** The listed rate for a minimum refresh rate: 0, no minimum, is the lowest one. */
    private int closestRefreshRate(float rate) {
        int closest = mRefreshRates[mRefreshRates.length - 1];
        if (Float.isInfinite(rate)) {
            return mRefreshRates[0];
        }
        for (int candidate : mRefreshRates) {
            if (Math.abs(candidate - rate) < Math.abs(closest - rate)) {
                closest = candidate;
            }
        }
        return closest;
    }
}
