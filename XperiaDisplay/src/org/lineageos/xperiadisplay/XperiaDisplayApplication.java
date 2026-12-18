/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.xperiadisplay;

import android.app.Application;
import android.os.UserHandle;

public class XperiaDisplayApplication extends Application {
    @Override
    public void onCreate() {
        super.onCreate();
        // The display HAL and the panel are shared by all users: only the system user's
        // process drives them.
        if (UserHandle.myUserId() == UserHandle.USER_SYSTEM) {
            DisplayBooster.getInstance(this).start();
        }
    }
}
