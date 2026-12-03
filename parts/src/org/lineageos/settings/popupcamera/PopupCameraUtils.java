/*
 * Copyright (C) The LineageOS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

package org.lineageos.settings.popupcamera;

import android.content.Context;
import android.content.Intent;
import android.util.Log;

public class PopupCameraUtils {

    private static final String TAG = "PopupCameraUtils";
    private static final boolean DEBUG = false;

    private static final boolean isPopUpMotorAvailable() {
        return PopupCameraService.getMotorService() != null;
    }

    protected static void startService(Context context) {
        if (DEBUG) Log.d(TAG, "Starting service");
        context.startService(new Intent(context, PopupCameraService.class));
    }

    protected static void stopService(Context context) {
        if (DEBUG) Log.d(TAG, "Stopping service");
        context.stopService(new Intent(context, PopupCameraService.class));
    }

    public static void checkPopupCameraService(Context context) {
        if (isPopUpMotorAvailable()) {
            startService(context);
        } else {
            stopService(context);
        }
    }
}
