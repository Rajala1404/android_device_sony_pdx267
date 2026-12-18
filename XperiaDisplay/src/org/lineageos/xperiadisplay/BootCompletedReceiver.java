/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.xperiadisplay;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.os.UserHandle;

public class BootCompletedReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context context, Intent intent) {
        if (!Intent.ACTION_BOOT_COMPLETED.equals(intent.getAction())) {
            return;
        }
        int userId = UserHandle.myUserId();
        RefreshRate.applyDefaults(context, userId);
        if (userId == UserHandle.USER_SYSTEM) {
            DisplayBooster.getInstance(context).onBootCompleted();
        }
    }
}
