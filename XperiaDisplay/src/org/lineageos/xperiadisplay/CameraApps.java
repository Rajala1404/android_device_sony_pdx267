/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.xperiadisplay;

import android.content.Context;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.Signature;

import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.HexFormat;
import java.util.Set;

/**
 * Sony's camera apps, from the auto_provisional_app_list of stock's DisplayBooster overlay for
 * pdx267. As DisplayBooster does, an app counts if its package is listed and its signing
 * certificate is one of the listed ones.
 */
final class CameraApps {
    private static final Set<String> PACKAGES = Set.of(
            "com.sonyericsson.android.camera3d",
            "com.sonymobile.cinemapro",
            "com.sonymobile.photopro",
            "jp.co.sony.mc.cameraapp",
            "jp.co.sony.mc.videopro");

    /** SHA-256 of the signing certificates */
    private static final Set<String> SIGNATURES = Set.of(
            "B86B971D094A9948978DB398419F693B570D9F30A134934FEBD2799238E8C131",
            "BA96BD54B5E71823644C826309AB4B2AAF2543021779E40D46F5A151BDCE4F62",
            "BC01A8CD9E5D87854F6DC4C84AED49EDC34AC196C00B89623CEA6CCBBDEA627B",
            "F228294969344CB0D9872F5B6735956013CC7F9A3A1678218A1DE87F1E0AFB84");

    private CameraApps() {}

    static boolean contains(Context context, String packageName) {
        if (packageName == null || !PACKAGES.contains(packageName)) {
            return false;
        }
        PackageInfo info;
        try {
            info = context.getPackageManager().getPackageInfo(packageName,
                    PackageManager.GET_SIGNING_CERTIFICATES);
        } catch (PackageManager.NameNotFoundException e) {
            return false;
        }
        if (info.signingInfo == null) {
            return false;
        }
        for (Signature signature : info.signingInfo.getApkContentsSigners()) {
            if (SIGNATURES.contains(sha256(signature.toByteArray()))) {
                return true;
            }
        }
        return false;
    }

    private static String sha256(byte[] data) {
        try {
            return HexFormat.of().withUpperCase().formatHex(
                    MessageDigest.getInstance("SHA-256").digest(data));
        } catch (NoSuchAlgorithmException e) {
            return "";
        }
    }
}
