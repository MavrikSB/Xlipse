// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.app.AlertDialog;
import android.content.Context;
import android.content.DialogInterface;
import android.os.Build;
import android.view.View;
import android.widget.Button;









final class Dialogs {
    static void blurBackdrop(View view, int radius) {
    }

    static void unblurBackdrop(View view) {
    }

    private Dialogs() {
    }

    static AlertDialog.Builder builder(Context context) {
        return new AlertDialog.Builder(context, R.style.Idroid_Dialog);
    }

    
    static AlertDialog danger(AlertDialog dialog) {
        return tint(dialog, DialogInterface.BUTTON_POSITIVE, R.color.error);
    }

    
    static AlertDialog tint(AlertDialog dialog, int whichButton, int colorRes) {
        if (dialog == null) return null;
        Button button = dialog.getButton(whichButton);
        if (button != null) button.setTextColor(dialog.getContext().getColor(colorRes));
        return dialog;
    }
}
