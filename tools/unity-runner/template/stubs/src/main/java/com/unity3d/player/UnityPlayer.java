package com.unity3d.player;

import android.content.Context;
import android.content.res.Configuration;
import android.view.InputEvent;
import android.widget.FrameLayout;

/**
 * Compile-only stand-in for Unity's UnityPlayer, with just what PortHub's GameActivity calls. It never ends up in an
 * APK: the game's APK gets Unity's real class from the player PortHub downloads on the device.
 */
public class UnityPlayer extends FrameLayout {
    public UnityPlayer(Context context) { super(context); throw new UnsupportedOperationException("stub"); }
    public void quit() {}
    public void destroy() {}
    public void pause() {}
    public void resume() {}
    public void start() {}
    public void stop() {}
    public void lowMemory() {}
    public void configurationChanged(Configuration c) {}
    public void windowFocusChanged(boolean focus) {}
    public boolean injectEvent(InputEvent e) { return false; }
}
