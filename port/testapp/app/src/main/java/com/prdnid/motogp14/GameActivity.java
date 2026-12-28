package com.prdnid.motogp14;

import android.app.NativeActivity;
import android.widget.Toast;

public class GameActivity extends NativeActivity {
    // Dipanggil dari kode native
    public void showToast(String s) {
        runOnUiThread(() -> Toast.makeText(this, s, Toast.LENGTH_LONG).show());
    }
    public void showGameMenu() { }
}
