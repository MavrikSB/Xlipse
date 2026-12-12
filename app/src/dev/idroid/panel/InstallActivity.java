// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.app.Activity;
import android.content.ClipData;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.Locale;

public final class InstallActivity extends Activity {
    private static final int PICK_IPA = 0x4950;

    static void pick(Activity source) {
        Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT)
                .addCategory(Intent.CATEGORY_OPENABLE)
                .setType("*/*");
        try {
            source.startActivityForResult(pick, PICK_IPA);
        } catch (android.content.ActivityNotFoundException e) {
            Toast.makeText(source, R.string.ipa_no_picker, Toast.LENGTH_LONG).show();
        }
    }

    static void picked(Activity source, int request, int result, Intent data) {
        if (request != PICK_IPA || result != RESULT_OK) return;
        Uri uri = data == null ? null : data.getData();
        if (uri == null || !"content".equals(uri.getScheme())) {
            Toast.makeText(source, R.string.ipa_invalid_selection, Toast.LENGTH_LONG).show();
            return;
        }
        Intent open = new Intent(source, InstallActivity.class)
                .setAction(Intent.ACTION_VIEW).setData(uri)
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        try {
            source.startActivity(open);
        } catch (SecurityException e) {
            Toast.makeText(source, R.string.ipa_invalid_selection, Toast.LENGTH_LONG).show();
        }
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        finish();
        if (Setup.needed(this)) {
            Toast.makeText(this, R.string.ipa_no_ios, Toast.LENGTH_LONG).show();
            return;
        }
        if (Device.current(this) != Device.PHONE) {
            Toast.makeText(this, R.string.ipa_phone_only, Toast.LENGTH_LONG).show();
            return;
        }
        ClipData clip = null;
        for (Uri u : files(getIntent())) {
            String name = Installer.displayName(this, u);
            if (name != null && !name.toLowerCase(Locale.ROOT).endsWith(".ipa")) {
                Toast.makeText(this, getString(R.string.ipa_not_ipa, name), Toast.LENGTH_LONG).show();
                continue;
            }
            if (clip == null) clip = ClipData.newRawUri(null, u);
            else clip.addItem(new ClipData.Item(u));
        }
        if (clip == null) return;
        Intent i = new Intent(this, MainActivity.class)
                .setAction(Installer.ACTION)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT
                        | Intent.FLAG_GRANT_READ_URI_PERMISSION);
        i.setClipData(clip);
        try {
            startActivity(i);
        } catch (SecurityException e) {
            Toast.makeText(this, getString(R.string.ipa_read_failed, clip.getItemAt(0).getUri()), Toast.LENGTH_LONG).show();
        }
    }

    private static ArrayList<Uri> files(Intent intent) {
        ArrayList<Uri> out = new ArrayList<>();
        String action = intent == null ? null : intent.getAction();
        if (Intent.ACTION_VIEW.equals(action) && intent.getData() != null) {
            out.add(intent.getData());
        } else if (Intent.ACTION_SEND.equals(action)) {
            Uri u = intent.getParcelableExtra(Intent.EXTRA_STREAM);
            if (u != null) out.add(u);
        } else if (Intent.ACTION_SEND_MULTIPLE.equals(action)) {
            ArrayList<Uri> us = intent.getParcelableArrayListExtra(Intent.EXTRA_STREAM);
            if (us != null) out.addAll(us);
        }
        return out;
    }
}
