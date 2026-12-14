package dev.porthub.hadesprobe;

import android.app.NativeActivity;
import android.os.Bundle;
import android.view.Surface;
import android.view.SurfaceControl;
import android.view.AttachedSurfaceControl;
import java.io.File;
import java.io.InputStream;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;

public final class GameActivity extends NativeActivity {
    private SurfaceControl layer;
    private Surface surface;

    // The guest swapchain outlives Android's window when Home is pressed.
    // Reparent the same buffer queue to each new activity window.
    public Surface renderSurface(int width, int height) {
        if (android.os.Build.VERSION.SDK_INT < 31) return null;
        AttachedSurfaceControl root = getWindow().getDecorView().getRootSurfaceControl();
        if (root == null) return null;
        if (layer == null) {
            layer = new SurfaceControl.Builder().setName("Hades Vulkan")
                    .setBufferSize(width, height).build();
            surface = new Surface(layer);
        }
        try (SurfaceControl.Transaction tx = root.buildReparentTransaction(layer)) {
            if (tx == null) return null;
            tx.setLayer(layer, 1).setVisibility(layer, true).apply();
        }
        return surface;
    }
    @Override protected void onCreate(Bundle state) {
        // The native engine remains alive across Activity recreation and Home.
        synchronized (SaveProvider.class) { SaveProvider.gameStarted = true; }
        File dir = getFilesDir();
        try (InputStream stub = getAssets().open("stub-x64")) {
            File runtime = new File(dir, "stub-x64");
            Files.copy(stub, runtime.toPath(), StandardCopyOption.REPLACE_EXISTING);
            if (!runtime.setExecutable(true, true)) throw new java.io.IOException("Cannot mark stub executable");
        } catch (java.io.IOException ex) {
            throw new IllegalStateException("Cannot prepare the x64 runtime", ex);
        }
        File fmod = new File(dir, "fmod");
        if (new File(fmod, "libfmodstudio.so").isFile()) {
            org.fmod.FMOD.init(this);
            System.load(new File(fmod, "libfmod.so").getAbsolutePath());
            System.load(new File(fmod, "libfmodstudio.so").getAbsolutePath());
        }
        super.onCreate(state);
    }
}
