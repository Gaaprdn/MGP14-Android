package com.prdnid.motogp14;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.provider.Settings;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;
import java.io.File;

public class MainActivity extends Activity {
    private static final File DIR = new File("/storage/emulated/0/PrdnID/MotoGP14");
    private TextView status;

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        LinearLayout v = new LinearLayout(this);
        v.setOrientation(LinearLayout.VERTICAL);
        v.setPadding(48, 120, 48, 48);
        status = new TextView(this);
        Button go = new Button(this);
        go.setText("Jalankan");
        go.setOnClickListener(x -> {
            if (!Environment.isExternalStorageManager()) {
                startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                        Uri.parse("package:" + getPackageName())));
            } else {
                go.setEnabled(false);
                status.setText("Menyiapkan teks menu...");
                new Thread(() -> {
                    String r;
                    try {
                        r = TextPatch.apply(new File(DIR, "ux0/app/PCSB00316/MENU.PSARC"));
                    } catch (Throwable t) {
                        r = "gagal: " + t;
                    }
                    String msg = "Teks menu: " + r;
                    android.util.Log.i("MotoGP14", msg);
                    runOnUiThread(() -> {
                        go.setEnabled(true);
                        Toast.makeText(this, msg, Toast.LENGTH_LONG).show();
                        startActivity(new Intent(this, GameActivity.class));
                    });
                }).start();
            }
        });
        v.addView(status);
        v.addView(go);
        setContentView(v);
    }

    @Override protected void onResume() {
        super.onResume();
        if (!Environment.isExternalStorageManager()) {
            status.setText("Tekan Jalankan lalu beri izin akses semua file.");
            return;
        }
        DIR.mkdirs();
        status.setText("Folder: " + DIR
                + "\neboot.bin.elf: " + mark("eboot.bin.elf")
                + "\nux0/app/PCSB00316: " + mark("ux0/app/PCSB00316")
                + "\n\nLog: gravityport.log dan runtime.log di folder itu.");
    }

    private String mark(String p) { return new File(DIR, p).exists() ? "ada" : "BELUM ADA"; }
}
