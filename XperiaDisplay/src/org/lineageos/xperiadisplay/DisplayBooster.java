/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.xperiadisplay;

import android.app.ActivityManager;
import android.app.ActivityTaskManager;
import android.app.TaskStackListener;
import android.content.BroadcastReceiver;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.SharedPreferences;
import android.database.ContentObserver;
import android.hardware.display.BrightnessInfo;
import android.hardware.display.ColorDisplayManager;
import android.hardware.display.DisplayManager;
import android.net.Uri;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.PowerManager;
import android.os.RemoteException;
import android.os.UserHandle;
import android.provider.Settings;
import android.util.Log;
import android.view.Display;

import androidx.preference.PreferenceManager;

import java.util.Objects;

import vendor.semc.hardware.aidldisplay.ColorMode;
import vendor.semc.hardware.aidldisplay.SsppColorMode;

/**
 * The parts of Sony's DisplayBooster that LineageOS can run. It feeds Sony's display HAL the
 * ambient light, the brightness mode and the high brightness state, which the HAL needs for
 * tone mapping in sunlight and its backlight boost, switches the HAL's Real-time HDR drive and
 * keeps its adaptive color off (see ADAPTIVE_COLOR_AVAILABLE). It turns Creator mode on while
 * one of Sony's camera apps is in front and dims the screen after three hours of manual
 * brightness above the normal maximum.
 */
final class DisplayBooster {
    private static final String TAG = "XperiaDisplay";

    static final String KEY_REALTIME_HDR_DRIVE = "realtime_hdr_drive";
    static final String KEY_ADAPTIVE_COLOR = "adaptive_color";
    static final String KEY_CAMERA_CREATOR_MODE = "camera_creator_mode";
    /** Color mode to go back to when Creator mode was turned on for a camera app */
    private static final String KEY_COLOR_MODE_BEFORE_CAMERA = "color_mode_before_camera";

    /** XperiaParts' Creator mode switch, a secure setting of the system user */
    private static final String CREATOR_MODE_ENABLE = "cm_enable";

    // Users of the light sensor, as in DisplayBooster's BrightnessModeObserver
    private static final int SENSOR_HBM = 1;
    private static final int SENSOR_LTM = 1 << 1;
    private static final int SENSOR_HDR_DRIVE = 1 << 2;
    private static final int SENSOR_ADAPTIVE_COLOR = 1 << 3;

    /** notify_adaptive_color_mode_status() came with version 2 of the display HAL */
    private static final int MIN_VERSION_ADAPTIVE_COLOR = 2;

    /**
     * Adaptive color is kept off. The HAL does not apply the color matrix it computes, but hands
     * it to a callback that only Sony's system server implements, which applies it through a
     * SurfaceFlinger transaction LineageOS does not have. Turned on, it changed nothing but
     * filled the log with "update_color_matrix_acm: registerCallback failed".
     */
    static final boolean ADAPTIVE_COLOR_AVAILABLE = false;

    /** DisplayBooster's DeboostController dims the screen after this long */
    private static final long BOOST_TIMEOUT_MS = 3 * 60 * 60 * 1000L;
    private static final float BRIGHTNESS_EPSILON = 1e-6f;

    private static final long BOOT_RESEND_DELAY_MS = 2000;
    private static final long RECONNECT_DELAY_MS = 1000;

    private static DisplayBooster sInstance;

    private final Context mContext;
    private final Handler mHandler;
    private final SharedPreferences mPrefs;
    private final DisplayManager mDisplayManager;
    private final ColorDisplayManager mColorDisplayManager;
    private final PowerManager mPowerManager;
    private final SemcDisplay mSemcDisplay;
    private final LightSensorFeed mLightSensorFeed;
    private final float mNormalMaxBrightness;
    private final Uri mBrightnessModeUri =
            Settings.System.getUriFor(Settings.System.SCREEN_BRIGHTNESS_MODE);
    private final Uri mCreatorModeUri = Settings.Secure.getUriFor(CREATOR_MODE_ENABLE);

    private boolean mStarted;

    // State of the device
    private boolean mScreenOn = true;
    private boolean mDoze;
    private boolean mAutoBrightness;
    private int mHbmMode;
    private float mBrightness;
    private boolean mPowerSave;
    private boolean mCreatorMode;
    private boolean mForegroundIsCameraApp;
    private boolean mInCameraApp;

    // Last values passed to the HAL, null when unknown
    private Integer mSentSbm;
    private Integer mSentHbm;
    private Boolean mSentHdrDrive;
    private Boolean mSentAdaptiveColor;

    private final Runnable mBoostTimeout = this::onBoostTimeout;

    private final DisplayManager.DisplayListener mDisplayListener =
            new DisplayManager.DisplayListener() {
                @Override
                public void onDisplayAdded(int displayId) {}

                @Override
                public void onDisplayRemoved(int displayId) {}

                @Override
                public void onDisplayChanged(int displayId) {
                    if (displayId == Display.DEFAULT_DISPLAY) {
                        readDisplay();
                        update();
                    }
                }
            };

    private final ContentObserver mSettingsObserver = new ContentObserver(null) {
        @Override
        public void onChange(boolean selfChange, Uri uri) {
            mHandler.post(() -> onSettingChanged(uri));
        }
    };

    private final BroadcastReceiver mReceiver = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            String action = intent.getAction();
            if (Intent.ACTION_SCREEN_ON.equals(action)) {
                restartBoostTimeout();
            } else if (Intent.ACTION_SCREEN_OFF.equals(action)) {
                mHandler.removeCallbacks(mBoostTimeout);
            } else if (PowerManager.ACTION_POWER_SAVE_MODE_CHANGED.equals(action)) {
                mPowerSave = mPowerManager.isPowerSaveMode();
                update();
            } else if (Intent.ACTION_USER_SWITCHED.equals(action)) {
                onUserSwitched();
            }
        }
    };

    private final SharedPreferences.OnSharedPreferenceChangeListener mPrefsListener;

    private final TaskStackListener mTaskStackListener = new TaskStackListener() {
        @Override
        public void onTaskStackChanged() {
            mHandler.post(DisplayBooster.this::updateForegroundApp);
        }

        // onTaskStackChanged() is not sent when an app closes while the screen is off, as the
        // camera app does if a double press of the power key opened it. These two are, when its
        // task goes and when the next app gets the focus.
        @Override
        public void onTaskRemoved(int taskId) {
            mHandler.post(DisplayBooster.this::updateForegroundApp);
        }

        @Override
        public void onTaskFocusChanged(int taskId, boolean focused) {
            mHandler.post(DisplayBooster.this::updateForegroundApp);
        }
    };

    static synchronized DisplayBooster getInstance(Context context) {
        if (sInstance == null) {
            sInstance = new DisplayBooster(context);
        }
        return sInstance;
    }

    private DisplayBooster(Context context) {
        mContext = context.getApplicationContext();
        HandlerThread thread = new HandlerThread(TAG);
        thread.start();
        mHandler = new Handler(thread.getLooper());
        mPrefsListener = (prefs, key) -> mHandler.post(this::update);
        // The settings fragment stores its switches in device protected storage
        mPrefs = PreferenceManager.getDefaultSharedPreferences(
                mContext.createDeviceProtectedStorageContext());
        mDisplayManager = mContext.getSystemService(DisplayManager.class);
        mColorDisplayManager = mContext.getSystemService(ColorDisplayManager.class);
        mPowerManager = mContext.getSystemService(PowerManager.class);
        mSemcDisplay = new SemcDisplay(() -> mHandler.post(this::onHalDied));
        mLightSensorFeed = new LightSensorFeed(mContext, mHandler, mSemcDisplay);
        mNormalMaxBrightness = Float.parseFloat(
                mContext.getString(R.string.config_normal_max_brightness));
    }

    void start() {
        mHandler.post(() -> {
            if (mStarted) {
                return;
            }
            mStarted = true;
            registerListeners();
            readDisplay();
            mAutoBrightness = readAutoBrightness();
            mPowerSave = mPowerManager.isPowerSaveMode();
            mCreatorMode = readCreatorMode();
            mForegroundIsCameraApp = CameraApps.contains(mContext, getForegroundPackage());
            // A camera app was in front when this process stopped: go back to the color mode
            // from before it once no camera app is.
            mInCameraApp = mPrefs.getInt(KEY_COLOR_MODE_BEFORE_CAMERA, -1) >= 0;
            restartBoostTimeout();
            connect();
        });
    }

    /** XperiaParts sets the HAL up when the boot completes, so send everything again after it. */
    void onBootCompleted() {
        mHandler.postDelayed(() -> {
            if (mStarted && mSemcDisplay.isConnected()) {
                resend();
            }
        }, BOOT_RESEND_DELAY_MS);
    }

    /** The dim layer was touched away. */
    void onDimLayerDismissed() {
        mHandler.post(this::restartBoostTimeout);
    }

    private void registerListeners() {
        mDisplayManager.registerDisplayListener(mDisplayListener, mHandler,
                DisplayManager.EVENT_TYPE_DISPLAY_STATE
                        | DisplayManager.EVENT_TYPE_DISPLAY_BRIGHTNESS);

        ContentResolver resolver = mContext.getContentResolver();
        resolver.registerContentObserver(mBrightnessModeUri, false, mSettingsObserver,
                UserHandle.USER_ALL);
        resolver.registerContentObserver(mCreatorModeUri, false, mSettingsObserver,
                UserHandle.USER_SYSTEM);

        IntentFilter filter = new IntentFilter();
        filter.addAction(Intent.ACTION_SCREEN_ON);
        filter.addAction(Intent.ACTION_SCREEN_OFF);
        filter.addAction(PowerManager.ACTION_POWER_SAVE_MODE_CHANGED);
        filter.addAction(Intent.ACTION_USER_SWITCHED);
        mContext.registerReceiver(mReceiver, filter, null, mHandler,
                Context.RECEIVER_NOT_EXPORTED);

        mPrefs.registerOnSharedPreferenceChangeListener(mPrefsListener);

        try {
            ActivityTaskManager.getService().registerTaskStackListener(mTaskStackListener);
        } catch (RemoteException e) {
            Log.e(TAG, "Failed to watch the foreground app", e);
        }
    }

    private void connect() {
        if (mSemcDisplay.connect()) {
            resend();
        }
    }

    private void resend() {
        mSentSbm = null;
        mSentHbm = null;
        mSentHdrDrive = null;
        mSentAdaptiveColor = null;
        update();
    }

    private void onHalDied() {
        Log.w(TAG, "The display HAL died");
        mSemcDisplay.disconnect();
        mLightSensorFeed.setEnabled(false);
        mHandler.postDelayed(this::connect, RECONNECT_DELAY_MS);
    }

    private void onSettingChanged(Uri uri) {
        if (mCreatorModeUri.equals(uri)) {
            mCreatorMode = readCreatorMode();
            // Creator mode was switched by hand while a camera app had it on: keep that choice
            // when the camera app goes away.
            forgetColorModeBeforeCamera();
        } else {
            mAutoBrightness = readAutoBrightness();
        }
        update();
    }

    private void onUserSwitched() {
        RefreshRate.applyDefaults(mContext, ActivityManager.getCurrentUser());
        mAutoBrightness = readAutoBrightness();
        update();
    }

    private void updateForegroundApp() {
        boolean cameraApp = CameraApps.contains(mContext, getForegroundPackage());
        if (cameraApp != mForegroundIsCameraApp) {
            mForegroundIsCameraApp = cameraApp;
            update();
        }
    }

    private static String getForegroundPackage() {
        try {
            ActivityTaskManager.RootTaskInfo info =
                    ActivityTaskManager.getService().getFocusedRootTaskInfo();
            if (info != null && info.topActivity != null) {
                return info.topActivity.getPackageName();
            }
        } catch (RemoteException e) {
            Log.e(TAG, "Failed to get the foreground app", e);
        }
        return null;
    }

    private void readDisplay() {
        Display display = mDisplayManager.getDisplay(Display.DEFAULT_DISPLAY);
        if (display == null) {
            return;
        }
        // As DisplayBooster: doze counts as screen on, with AOD
        int state = display.getState();
        mDoze = state == Display.STATE_DOZE || state == Display.STATE_DOZE_SUSPEND;
        mScreenOn = mDoze || state == Display.STATE_ON || state == Display.STATE_VR
                || state == Display.STATE_ON_SUSPEND;
        BrightnessInfo info = display.getBrightnessInfo();
        if (info != null) {
            mHbmMode = info.highBrightnessMode;
            mBrightness = info.brightness;
        }
    }

    private boolean readAutoBrightness() {
        return Settings.System.getIntForUser(mContext.getContentResolver(),
                Settings.System.SCREEN_BRIGHTNESS_MODE,
                Settings.System.SCREEN_BRIGHTNESS_MODE_MANUAL, UserHandle.USER_CURRENT)
                == Settings.System.SCREEN_BRIGHTNESS_MODE_AUTOMATIC;
    }

    private boolean readCreatorMode() {
        return isCreatorModeEnabled(mContext);
    }

    /** Whether XperiaParts' Creator mode switch is on. */
    static boolean isCreatorModeEnabled(Context context) {
        return Settings.Secure.getIntForUser(context.getContentResolver(), CREATOR_MODE_ENABLE,
                0, UserHandle.USER_SYSTEM) != 0;
    }

    private void update() {
        if (!mSemcDisplay.isConnected()) {
            return;
        }
        updateCameraApp();

        boolean screenOn = mScreenOn && !mDoze;
        // Battery saver turns off what STAMINA mode turns off on stock, except Real-time HDR
        // drive and adaptive color.
        int sbm = !mPowerSave && screenOn && mAutoBrightness ? 1 : 0;
        int hbm = mPowerSave ? BrightnessInfo.HIGH_BRIGHTNESS_MODE_OFF : mHbmMode;
        boolean hdrDrive = screenOn && mPrefs.getBoolean(KEY_REALTIME_HDR_DRIVE, true);
        boolean adaptiveColorSupported =
                mSemcDisplay.getVersion() >= MIN_VERSION_ADAPTIVE_COLOR;
        // Sent once per connection even while unavailable, so that the HAL turns it off
        boolean adaptiveColor = ADAPTIVE_COLOR_AVAILABLE && adaptiveColorSupported && screenOn
                && !mCreatorMode && !mInCameraApp && mPrefs.getBoolean(KEY_ADAPTIVE_COLOR, true);

        if (!Objects.equals(mSentSbm, sbm)) {
            mSemcDisplay.notifySbmStatus(sbm);
            mSentSbm = sbm;
        }
        if (!Objects.equals(mSentHbm, hbm)) {
            mSemcDisplay.notifyHbmStatus(hbm);
            mSentHbm = hbm;
        }
        if (!Objects.equals(mSentHdrDrive, hdrDrive)) {
            mSemcDisplay.setHdrTmMode(hdrDrive);
            mSentHdrDrive = hdrDrive;
        }
        if (adaptiveColorSupported && !Objects.equals(mSentAdaptiveColor, adaptiveColor)) {
            mSemcDisplay.notifyAdaptiveColorModeStatus(adaptiveColor);
            mSentAdaptiveColor = adaptiveColor;
        }

        int sensorUsers = (hbm == BrightnessInfo.HIGH_BRIGHTNESS_MODE_HDR ? SENSOR_HBM : 0)
                | (sbm == 1 ? SENSOR_LTM : 0)
                | (hdrDrive ? SENSOR_HDR_DRIVE : 0)
                | (adaptiveColor ? SENSOR_ADAPTIVE_COLOR : 0);
        mLightSensorFeed.setEnabled(mScreenOn && sensorUsers != 0);
    }

    /**
     * DisplayBooster's provisional state: Creator mode and a neutral white point while one of
     * Sony's camera apps is in front. If Creator mode was on before, it stays on afterwards.
     */
    private void updateCameraApp() {
        boolean inCameraApp = mForegroundIsCameraApp
                && mPrefs.getBoolean(KEY_CAMERA_CREATOR_MODE, true);
        if (inCameraApp == mInCameraApp) {
            return;
        }
        mInCameraApp = inCameraApp;
        if (inCameraApp) {
            mSemcDisplay.setPrimaryPccMatrix(0f, 0f, 0f);
            if (!mCreatorMode) {
                mPrefs.edit().putInt(KEY_COLOR_MODE_BEFORE_CAMERA,
                        mColorDisplayManager.getColorMode()).commit();
                applyCreatorMode(true, ColorDisplayManager.COLOR_MODE_NATURAL);
                Log.i(TAG, "Creator mode on for a camera app");
            }
            return;
        }
        int colorMode = mPrefs.getInt(KEY_COLOR_MODE_BEFORE_CAMERA, -1);
        if (colorMode < 0) {
            return;
        }
        forgetColorModeBeforeCamera();
        if (!mCreatorMode) {
            applyCreatorMode(false, colorMode);
            Log.i(TAG, "Creator mode off after a camera app");
        }
    }

    /** What XperiaParts' CreatorModeUtils.setMode() does, without changing its setting. */
    private void applyCreatorMode(boolean enabled, int colorMode) {
        mSemcDisplay.setSsppColorMode(enabled
                ? SsppColorMode.SSPP_MODE_CREATOR : SsppColorMode.SSPP_MODE_STANDARD);
        try {
            mColorDisplayManager.setColorMode(colorMode);
        } catch (IllegalArgumentException e) {
            Log.e(TAG, "Failed to set color mode " + colorMode, e);
        }
        mSemcDisplay.setColorMode(enabled
                ? ColorMode.CGAMUT_MODE_CREATOR : ColorMode.CGAMUT_MODE_STANDARD);
    }

    private void forgetColorModeBeforeCamera() {
        mPrefs.edit().remove(KEY_COLOR_MODE_BEFORE_CAMERA).commit();
    }

    private void restartBoostTimeout() {
        mHandler.removeCallbacks(mBoostTimeout);
        if (mPowerManager.isInteractive()) {
            mHandler.postDelayed(mBoostTimeout, BOOST_TIMEOUT_MS);
        }
    }

    /** DisplayBooster's DeboostController: dim manual brightness at or above the normal max. */
    private void onBoostTimeout() {
        readDisplay();
        if (mAutoBrightness || mBrightness < mNormalMaxBrightness - BRIGHTNESS_EPSILON) {
            restartBoostTimeout();
            return;
        }
        Log.i(TAG, "Brightness " + mBrightness + " for three hours, dimming the screen");
        Intent intent = new Intent(mContext, DimLayerActivity.class)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        mContext.startActivityAsUser(intent, UserHandle.SYSTEM);
    }
}
