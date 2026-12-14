package dev.porthub.unityrunner;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageManager;
import android.os.Bundle;
import android.widget.Toast;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;

/**
 * The launcher. When the game was built with a saves folder in shared storage (-PsavesDir=..., matching the
 * patcher's PATCH_PERSISTENT), it gets storage access before the game starts, since Unity's activity starts the
 * player in its own onCreate. Saves made before (in this app's own folder) are copied there once, while the folder
 * is still empty. Saves in shared storage outlive the app (reinstall, re-sign) and PortHub can put Steam Cloud saves
 * there. Without a saves folder it starts the game straight away.
 */
public class SavesActivity extends Activity {
    private static final int REQUEST_STORAGE = 1;
    private static final String[] STORAGE = { Manifest.permission.READ_EXTERNAL_STORAGE, Manifest.permission.WRITE_EXTERNAL_STORAGE };
    private String saves;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        try {
            ActivityInfo info = getPackageManager().getActivityInfo(getComponentName(), PackageManager.GET_META_DATA);
            if (info.metaData != null) saves = info.metaData.getString("porthub.saves");
        } catch (PackageManager.NameNotFoundException ignored) { }
        if (saves != null) saves = saves.trim();
        if (saves == null || saves.isEmpty()) startGame();
        else if (granted()) { prepareSaves(); startGame(); }
        else requestPermissions(STORAGE, REQUEST_STORAGE);
    }

    @Override public void onRequestPermissionsResult(int code, String[] permissions, int[] results) {
        if (code != REQUEST_STORAGE) return;
        if (granted()) { prepareSaves(); startGame(); return; }
        Toast.makeText(this, "This game keeps its saves in " + saves + ". Allow storage access in the app's settings, then open it again.",
            Toast.LENGTH_LONG).show();
        finish();
    }

    private boolean granted() {
        for (String p : STORAGE) if (checkSelfPermission(p) != PackageManager.PERMISSION_GRANTED) return false;
        return true;
    }

    private void startGame() {
        Intent game = new Intent(this, RunnerActivity.class);
        if (getIntent().getExtras() != null) game.putExtras(getIntent().getExtras());
        startActivity(game);
        finish();
        overridePendingTransition(0, 0);
    }

    private void prepareSaves() {
        File dest = new File(saves);
        String[] existing = dest.list();
        boolean empty = existing == null || existing.length == 0;
        dest.mkdirs();
        File old = getExternalFilesDir(null);
        if (!empty || old == null) return;
        File[] files = old.listFiles();
        // Unity's crash dumps (tombstone_NN) aren't saves.
        if (files != null) for (File f : files) if (!f.getName().startsWith("tombstone_")) copy(f, new File(dest, f.getName()));
    }

    private static void copy(File from, File to) {
        if (from.isDirectory()) {
            to.mkdirs();
            File[] kids = from.listFiles();
            if (kids != null) for (File k : kids) copy(k, new File(to, k.getName()));
            return;
        }
        try (InputStream in = new FileInputStream(from); OutputStream out = new FileOutputStream(to)) {
            byte[] buf = new byte[65536];
            for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
        } catch (Exception ignored) { }
    }
}
