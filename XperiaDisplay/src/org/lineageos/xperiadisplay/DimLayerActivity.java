/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.xperiadisplay;

import android.app.Activity;
import android.os.Bundle;
import android.view.MotionEvent;

/** DisplayBooster's dim layer: dims the screen until it is touched. */
public class DimLayerActivity extends Activity {
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.dim_layer);
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent event) {
        finish();
        return super.dispatchTouchEvent(event);
    }

    @Override
    protected void onPause() {
        DisplayBooster.getInstance(this).onDimLayerDismissed();
        super.onPause();
    }
}
