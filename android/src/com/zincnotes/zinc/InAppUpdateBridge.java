package com.zincnotes.zinc;

import android.app.Activity;

import com.google.android.play.core.appupdate.AppUpdateInfo;
import com.google.android.play.core.appupdate.AppUpdateManager;
import com.google.android.play.core.appupdate.AppUpdateManagerFactory;
import com.google.android.play.core.appupdate.AppUpdateOptions;
import com.google.android.play.core.install.model.AppUpdateType;
import com.google.android.play.core.install.model.UpdateAvailability;

public final class InAppUpdateBridge {
    private static final int UPDATE_REQUEST_CODE = 7101;
    private static final AppUpdateOptions UPDATE_OPTIONS =
            AppUpdateOptions.defaultOptions(AppUpdateType.IMMEDIATE);

    private static AppUpdateManager updateManager;
    private static AppUpdateInfo pendingUpdate;

    private InAppUpdateBridge() {
    }

    public static void checkForUpdate(Activity activity) {
        if (activity == null) {
            nativeOnUpdateCheckResult(false, 0, "Android activity is unavailable.");
            return;
        }

        activity.runOnUiThread(() -> {
            updateManager = AppUpdateManagerFactory.create(activity);
            updateManager.getAppUpdateInfo()
                    .addOnSuccessListener(info -> handleUpdateInfo(activity, info))
                    .addOnFailureListener(error -> nativeOnUpdateCheckResult(
                            false, 0, errorMessage(error)));
        });
    }

    public static void startUpdate(Activity activity) {
        if (activity == null) {
            nativeOnUpdateFlowError("Android activity is unavailable.");
            return;
        }

        activity.runOnUiThread(() -> {
            if (updateManager == null || pendingUpdate == null) {
                nativeOnUpdateFlowError("Update information expired. Check for updates again.");
                return;
            }
            launchUpdate(activity, pendingUpdate);
        });
    }

    private static void handleUpdateInfo(Activity activity, AppUpdateInfo info) {
        final int availability = info.updateAvailability();
        final boolean immediateAllowed = info.isUpdateTypeAllowed(UPDATE_OPTIONS);

        if (availability == UpdateAvailability.DEVELOPER_TRIGGERED_UPDATE_IN_PROGRESS
                && immediateAllowed) {
            pendingUpdate = info;
            nativeOnUpdateCheckResult(false, info.availableVersionCode(), "");
            launchUpdate(activity, info);
            return;
        }

        final boolean available = availability == UpdateAvailability.UPDATE_AVAILABLE
                && immediateAllowed;
        pendingUpdate = available ? info : null;
        nativeOnUpdateCheckResult(available, info.availableVersionCode(), "");
    }

    private static void launchUpdate(Activity activity, AppUpdateInfo info) {
        try {
            final boolean started = updateManager.startUpdateFlowForResult(
                    info, activity, UPDATE_OPTIONS, UPDATE_REQUEST_CODE);
            if (!started) {
                nativeOnUpdateFlowError("Google Play could not start the update.");
            }
        } catch (Exception error) {
            nativeOnUpdateFlowError(errorMessage(error));
        }
    }

    private static String errorMessage(Exception error) {
        final String message = error.getMessage();
        return message == null || message.isEmpty()
                ? "Google Play could not check for updates."
                : message;
    }

    private static native void nativeOnUpdateCheckResult(
            boolean available, int versionCode, String error);
    private static native void nativeOnUpdateFlowError(String error);
}
