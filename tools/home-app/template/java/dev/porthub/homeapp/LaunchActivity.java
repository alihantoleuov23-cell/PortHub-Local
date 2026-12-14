package dev.porthub.homeapp;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.widget.Toast;
import java.io.InputStream;
import java.util.Properties;

/**
 * Starts the game this app stands for: assets/porthub.properties (written by PortHub's HomeApps) names the runner's
 * package and activity and the extras PortHub passes it (the game's path, on-screen controls, controller-as-mouse), as when the game is
 * played from PortHub.
 */
public class LaunchActivity extends Activity {
    @Override protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        Properties p = new Properties();
        try (InputStream in = getAssets().open("porthub.properties")) {
            p.load(in);
            Intent intent = new Intent().setClassName(p.getProperty("package"), p.getProperty("activity"))
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            for (String name : p.stringPropertyNames()) {
                if (name.startsWith("extra.")) intent.putExtra(name.substring(6), p.getProperty(name));
                // Boolean extras ("flag.porthub_pad_mouse=true"), for runners that read getBooleanExtra.
                else if (name.startsWith("flag.")) intent.putExtra(name.substring(5), Boolean.parseBoolean(p.getProperty(name)));
            }
            startActivity(intent);
        } catch (Exception e) {
            Toast.makeText(this, "This game's app couldn't be started. Set the game up again in PortHub.", Toast.LENGTH_LONG).show();
        }
        finish();
    }
}
