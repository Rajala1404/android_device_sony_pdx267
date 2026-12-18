/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.xperiadisplay;

import android.os.IBinder;
import android.os.RemoteException;
import android.os.ServiceManager;
import android.util.Log;

import vendor.semc.hardware.aidldisplay.DispStatus;
import vendor.semc.hardware.aidldisplay.IDisplay;
import vendor.semc.hardware.aidldisplay.PccMatrix;

/**
 * Sony's display HAL, called the way Sony's DisplayBooster calls it. Like DisplayBooster,
 * this neither calls setup() nor registers a callback: XperiaParts does both.
 */
final class SemcDisplay {
    private static final String TAG = "XperiaDisplay";
    private static final String SERVICE = IDisplay.DESCRIPTOR + "/default";

    private interface Call {
        int run(IDisplay service) throws RemoteException;
    }

    private final IBinder.DeathRecipient mDeathRecipient;
    private IDisplay mService;
    private int mVersion;

    SemcDisplay(IBinder.DeathRecipient deathRecipient) {
        mDeathRecipient = deathRecipient;
    }

    /** Connects to the HAL, waiting for it to start, and returns whether it is available. */
    boolean connect() {
        if (mService != null) {
            return true;
        }
        if (!ServiceManager.isDeclared(SERVICE)) {
            Log.e(TAG, SERVICE + " is not declared");
            return false;
        }
        IBinder binder = ServiceManager.waitForDeclaredService(SERVICE);
        if (binder == null) {
            Log.e(TAG, SERVICE + " is not running");
            return false;
        }
        try {
            binder.linkToDeath(mDeathRecipient, 0);
            IDisplay service = IDisplay.Stub.asInterface(binder);
            mVersion = service.getInterfaceVersion();
            mService = service;
        } catch (RemoteException e) {
            Log.e(TAG, "Failed to connect to " + SERVICE, e);
            return false;
        }
        Log.i(TAG, "Connected to " + SERVICE + " version " + mVersion);
        return true;
    }

    void disconnect() {
        mService = null;
        mVersion = 0;
    }

    boolean isConnected() {
        return mService != null;
    }

    int getVersion() {
        return mVersion;
    }

    // The HAL returns the result of storing the light values as its status, so success reads as
    // DispStatus.ERROR; it logs its own failures. DisplayBooster ignores the status as well.
    void notifyAmbientLightValue(double lux) {
        call("notify_ambientlight_value", s -> s.notify_ambientlight_value(lux), false);
    }

    void notifyAmbientLightValues(float[] values) {
        call("notify_ambientlight_values", s -> s.notify_ambientlight_values(values), false);
    }

    void notifyHbmStatus(int status) {
        call("notify_hbm_status", s -> s.notify_hbm_status(status));
    }

    void notifySbmStatus(int status) {
        call("notify_sbm_status", s -> s.notify_sbm_status(status));
    }

    void setHdrTmMode(boolean enable) {
        call("set_hdr_tm_mode", s -> s.set_hdr_tm_mode(enable));
    }

    void notifyAdaptiveColorModeStatus(boolean enable) {
        call("notify_adaptive_color_mode_status",
                s -> s.notify_adaptive_color_mode_status(enable));
    }

    void setColorMode(int mode) {
        call("set_color_mode", s -> s.set_color_mode(mode));
    }

    void setSsppColorMode(int mode) {
        call("set_sspp_color_mode", s -> s.set_sspp_color_mode(mode));
    }

    void setPrimaryPccMatrix(float red, float green, float blue) {
        PccMatrix matrix = new PccMatrix();
        matrix.red = red;
        matrix.green = green;
        matrix.blue = blue;
        call("set_primary_pcc_matrix", s -> s.set_primary_pcc_matrix(matrix));
    }

    private void call(String name, Call call) {
        call(name, call, true);
    }

    private void call(String name, Call call, boolean checkStatus) {
        if (mService == null) {
            return;
        }
        try {
            int status = call.run(mService);
            if (checkStatus && status != DispStatus.SUCCESS) {
                Log.w(TAG, name + " returned " + status);
            }
        } catch (RemoteException | RuntimeException e) {
            Log.e(TAG, name + " failed", e);
        }
    }
}
