package dev.porthub.unityrunner;

import android.content.pm.ActivityInfo;
import android.content.pm.PackageManager;
import android.os.Bundle;

import com.unity3d.player.UnityPlayerActivity;

/** Unity's own activity, started with the command-line options set at build time (-PunityArgs=...). */
public class RunnerActivity extends UnityPlayerActivity {
    @Override protected void onCreate(Bundle savedInstanceState) {
        try {
            ActivityInfo info = getPackageManager().getActivityInfo(getComponentName(), PackageManager.GET_META_DATA);
            String args = info.metaData != null ? info.metaData.getString("porthub.unityArgs") : null;
            if (args != null && !args.trim().isEmpty() && getIntent().getStringExtra("unity") == null)
                getIntent().putExtra("unity", args.trim());
        } catch (PackageManager.NameNotFoundException ignored) { }
        super.onCreate(savedInstanceState);
    }
}
