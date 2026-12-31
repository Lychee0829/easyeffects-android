package com.lychee0829.easyeffects;

import android.app.Activity;
import android.content.DialogInterface;
import com.google.android.material.dialog.MaterialAlertDialogBuilder;

/** Language selector shown from the toolbar overflow menu of every activity. */
final class LanguageDialog {
    private LanguageDialog() {}

    static void show(final Activity activity) {
        final String[] values = {"system", "en", "zh"};
        final String[] labels = {
                Tr.t(activity, "Follow system"),
                Tr.t(activity, "English"),
                Tr.t(activity, "Simplified Chinese")
        };
        final String current = Tr.storedLang(activity);
        int checked = 0;
        for (int i = 0; i < values.length; i++) {
            if (values[i].equals(current)) {
                checked = i;
            }
        }
        new MaterialAlertDialogBuilder(activity)
                .setTitle(Tr.t(activity, "Language"))
                .setSingleChoiceItems(labels, checked, new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface dialog, int which) {
                        dialog.dismiss();
                        if (!values[which].equals(Tr.storedLang(activity))) {
                            Tr.setLang(activity, values[which]);
                            activity.recreate();
                        }
                    }
                })
                .setNegativeButton(Tr.t(activity, "Cancel"), null)
                .show();
    }
}
