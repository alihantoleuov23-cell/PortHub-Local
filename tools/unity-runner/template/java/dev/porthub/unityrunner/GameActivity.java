package dev.porthub.unityrunner;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.os.Bundle;
import android.view.InputDevice;
import android.view.InputEvent;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Window;
import android.widget.TextView;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;

import com.unity3d.player.UnityPlayer;

/**
 * PortHub's activity for a game run on Unity's Android player. It hosts Unity's UnityPlayer view and passes it the
 * activity's lifecycle and input. The game's asset bundles and saves live in shared storage (Internal storage/PortHub/...),
 * so the player is only started once storage access is granted. Keeping saves there means they outlive this app: it
 * can be rebuilt, re-signed or reinstalled without losing them, and PortHub can put Steam Cloud saves there.
 * Works with Unity 5's player (no start()/stop()/lowMemory(), built with a ContextWrapper), Unity 2017's, and 2019+
 * players, which dropped start()/stop() and take input through the
 * view's own key and motion handlers, and Unity 2023's, where the player (UnityPlayerForActivityOrService) is no longer
 * a view but holds one (getFrameLayout()); that player is driven through reflection, since the template compiles
 * against the older classes.
 */
public class GameActivity extends Activity {
    private static final int REQUEST_STORAGE = 1;
    private static final String[] STORAGE = { Manifest.permission.READ_EXTERNAL_STORAGE, Manifest.permission.WRITE_EXTERNAL_STORAGE };
    private UnityPlayer player;
    private boolean resumed;
    /** Unity 2019+ player: no start()/stop(), destroy() instead of quit(). */
    private boolean modern;
    /** Unity 5's player: no start()/stop() and no lowMemory(), but still quit() and injectEvent(). */
    private boolean legacy5;
    /** Unity 2023's player (UnityPlayerForActivityOrService), or null; [view] is its frame layout. */
    private Object player23;
    private android.view.View view;
    private TouchControlsView touchOverlay;
    private float virtualMouseX = -1f;
    private float virtualMouseY = -1f;

    @Override protected void onCreate(Bundle state) {
        requestWindowFeature(Window.FEATURE_NO_TITLE);
        super.onCreate(state);
        if (granted()) startPlayer();
        else requestPermissions(STORAGE, REQUEST_STORAGE);
    }

    @Override public void onRequestPermissionsResult(int code, String[] permissions, int[] results) {
        if (code != REQUEST_STORAGE) return;
        if (granted()) {
            // Start over in a new process rather than starting the player in this one. Android changes how this
            // process sees shared storage after the grant, and Unity then finds bundles it had open "modified" and
            // stops reading them (Risk of Rain 2's first launch: hundreds of "Archive file was modified" errors,
            // missing models). A restart only happens on the first launch.
            startActivity(new Intent(getIntent()).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK));
            android.os.Process.killProcess(android.os.Process.myPid());
        } else {
            TextView t = new TextView(this);
            t.setPadding(48, 48, 48, 48);
            t.setTextSize(18);
            t.setText(getString(R.string.storage_needed));
            setContentView(t);
        }
    }

    private boolean granted() {
        for (String p : STORAGE) if (checkSelfPermission(p) != PackageManager.PERMISSION_GRANTED) return false;
        return true;
    }

    private void startPlayer() {
        if (player != null) return;
        prepareSaves(property("saves"));
        keepLog(property("saves"));
        // Unity's player reads its command-line options (e.g. -force-gles30) from the "unity" extra.
        String args = property("args");
        if (args != null && !args.isEmpty() && getIntent().getStringExtra("unity") == null) getIntent().putExtra("unity", args);
        // "il2cppRoot=/path": the game folder for PortHub's IL2CPP loader, which reads it from files/il2cpp_root.
        String il2cppRoot = property("il2cppRoot");
        if (il2cppRoot != null) try (java.io.FileOutputStream out = new java.io.FileOutputStream(new java.io.File(getFilesDir(), "il2cpp_root"))) {
            out.write(il2cppRoot.getBytes(java.nio.charset.StandardCharsets.UTF_8));
        } catch (java.io.IOException ignored) { }
        // "env=NAME=value;NAME=value": set before the player loads Mono, which reads e.g. its GC settings at start.
        String env = property("env");
        if (env != null) for (String kv : env.split(";")) {
            int eq = kv.indexOf('=');
            if (eq > 0) try { android.system.Os.setenv(kv.substring(0, eq).trim(), kv.substring(eq + 1).trim(), true); } catch (Exception ignored) { }
        }
        seedPlayerPrefs(property("prefs"));
        if ("on".equals(property("fmod"))) loadFmod();
        player23 = newPlayer2023();
        if (player23 != null) {
            modern = true;
            view = (android.view.View) call23("getFrameLayout", new Class<?>[0]);
        } else {
            try { UnityPlayer.class.getMethod("start"); } catch (NoSuchMethodException e) { modern = true; }
            if (modern) try { UnityPlayer.class.getMethod("destroy"); } catch (NoSuchMethodException e) { modern = false; legacy5 = true; }
            player = newPlayer();
            String data = property("data");
            if (data != null && !data.isEmpty()) for (String archive : data.split("\\|")) addArchive(archive.trim());
            view = (android.view.View) (Object) player;
        }
        android.widget.FrameLayout root = new android.widget.FrameLayout(this);
        root.addView(view, new android.widget.FrameLayout.LayoutParams(
            android.view.ViewGroup.LayoutParams.MATCH_PARENT,
            android.view.ViewGroup.LayoutParams.MATCH_PARENT));
        touchOverlay = new TouchControlsView(this);
        root.addView(touchOverlay, new android.widget.FrameLayout.LayoutParams(
            android.view.ViewGroup.LayoutParams.MATCH_PARENT,
            android.view.ViewGroup.LayoutParams.MATCH_PARENT));
        setContentView(root);
        view.requestFocus();
    }

    /** Unity 2023's player, built with a lifecycle listener that sends the app to the background when Unity unloads. */
    private Object newPlayer2023() {
        Class<?> c;
        try { c = Class.forName("com.unity3d.player.UnityPlayerForActivityOrService"); } catch (ClassNotFoundException e) { return null; }
        try {
            Class<?> events = Class.forName("com.unity3d.player.IUnityPlayerLifecycleEvents");
            Object listener = java.lang.reflect.Proxy.newProxyInstance(getClassLoader(), new Class<?>[] { events },
                new java.lang.reflect.InvocationHandler() {
                    @Override public Object invoke(Object proxy, java.lang.reflect.Method m, Object[] a) {
                        if ("onUnityPlayerUnloaded".equals(m.getName())) moveTaskToBack(true);
                        return null;
                    }
                });
            return c.getConstructor(android.content.Context.class, events).newInstance(this, listener);
        } catch (java.lang.reflect.InvocationTargetException e) {
            throw new RuntimeException(e.getCause());
        } catch (ReflectiveOperationException e) {
            throw new RuntimeException(e);
        }
    }

    /** Calls a method of Unity 2023's player. */
    private Object call23(String name, Class<?>[] types, Object... args) {
        try {
            return player23.getClass().getMethod(name, types).invoke(player23, args);
        } catch (java.lang.reflect.InvocationTargetException e) {
            throw new RuntimeException(e.getCause());
        } catch (ReflectiveOperationException e) {
            throw new RuntimeException(e);
        }
    }

    /** Unity 2023: onTrimMemory(MemoryUsage.<level>). */
    @SuppressWarnings({ "unchecked", "rawtypes" })
    private void trim23(String level) {
        try {
            Class e = Class.forName("com.unity3d.player.UnityPlayerForActivityOrService$MemoryUsage");
            call23("onTrimMemory", new Class<?>[] { e }, Enum.valueOf(e, level));
        } catch (ClassNotFoundException ignored) { }
    }

    /**
     * "data=<zip>|<zip>...": Unity 5's player reads assets/bin/Data from these archives instead of from the APK, for
     * games too big for an APK (Ori's data is 9 GB). They are uncompressed zips, each under 4 GB, holding
     * assets/bin/Data/... the way an APK expansion (.obb) file does. The player looks files up in every archive it
     * has been given (the APK first, from its constructor) and takes its data path from the last one. A plain folder
     * does not work: Mono then can't open its assemblies.
     */
    private void addArchive(String path) {
        try {
            java.lang.reflect.Method m = UnityPlayer.class.getDeclaredMethod("nativeFile", String.class);
            m.setAccessible(true);
            m.invoke(player, path);
        } catch (ReflectiveOperationException e) {
            android.util.Log.w("PortHub", "could not give Unity the archive " + path, e);
        }
    }

    /**
     * "fmod=on": the game is a Windows build run through PortHub's IL2CPP loader and uses FMOD. FMOD's arm64 libraries
     * (in this APK, or in files/fmod) are loaded here, from Java, so their JNI_OnLoad finds org.fmod; the loader then
     * hands the game's FMOD calls to them. Without them the loader answers FMOD calls silently.
     */
    private void loadFmod() {
        try {
            File d = new File(getFilesDir(), "fmod");
            File core = new File(d, "libfmod.so"), studio = new File(d, "libfmodstudio.so");
            org.fmod.FMOD.init(this);
            if (core.isFile() && studio.isFile()) { System.load(core.getAbsolutePath()); System.load(studio.getAbsolutePath()); }
            else { System.loadLibrary("fmod"); System.loadLibrary("fmodstudio"); }
        } catch (Throwable t) {
            android.util.Log.w("PortHub", "FMOD not loaded: the game runs without sound", t);
        }
    }

    /** Unity 5's constructor takes a ContextWrapper; later players take a Context. */
    private UnityPlayer newPlayer() {
        try {
            try { return UnityPlayer.class.getConstructor(android.content.Context.class).newInstance(this); }
            catch (NoSuchMethodException e) { return UnityPlayer.class.getConstructor(android.content.ContextWrapper.class).newInstance(this); }
        } catch (java.lang.reflect.InvocationTargetException e) {
            throw new RuntimeException(e.getCause());
        } catch (ReflectiveOperationException e) {
            throw new RuntimeException(e);
        }
    }

    /** A value PortHub wrote into assets/porthub.properties ("saves=<path>", "args=<Unity options>"), or null. */
    /**
     * "prefs=KEY=int;KEY=int": PlayerPrefs defaults PortHub picked for this device, written before Unity reads them and
     * only for keys the game hasn't saved yet, so the player's own choices win. Unity keeps Android PlayerPrefs in the
     * shared preferences "<package>.v2.playerprefs", with URL-encoded keys.
     */
    private void seedPlayerPrefs(String prefs) {
        if (prefs == null || prefs.isEmpty()) return;
        android.content.SharedPreferences sp = getSharedPreferences(getPackageName() + ".v2.playerprefs", MODE_PRIVATE);
        android.content.SharedPreferences.Editor ed = sp.edit();
        boolean changed = false;
        for (String kv : prefs.split(";")) {
            int eq = kv.indexOf('=');
            if (eq <= 0) continue;
            String key = android.net.Uri.encode(kv.substring(0, eq).trim());
            if (sp.contains(key)) continue;
            try { ed.putInt(key, Integer.parseInt(kv.substring(eq + 1).trim())); changed = true; } catch (NumberFormatException ignored) { }
        }
        if (changed) ed.commit();
    }

    private String property(String key) {
        try (InputStream in = getAssets().open("porthub.properties");
             BufferedReader r = new BufferedReader(new InputStreamReader(in, "UTF-8"))) {
            for (String line; (line = r.readLine()) != null; )
                if (line.startsWith(key + "=")) return line.substring(key.length() + 1).trim();
        } catch (Exception ignored) { }
        return null;
    }

    /**
     * Makes sure the saves folder exists, and moves saves made before saves went to shared storage (in this app's own
     * folder) there, unless it already has some.
     */
    private void prepareSaves(String saves) {
        if (saves == null || saves.isEmpty()) return;
        File dest = new File(saves);
        String[] existing = dest.list();
        boolean empty = existing == null || existing.length == 0;
        dest.mkdirs();
        File old = getExternalFilesDir(null);
        if (!empty || old == null) return;
        File[] files = old.listFiles();
        if (files == null) return;
        for (File f : files) copy(f, new File(dest, f.getName()));
    }

    /**
     * Writes this run's log (the game's, the player's, and a crash report if it crashes) to last-run.log next to the
     * saves folder (Internal storage/PortHub/<game>/last-run.log), so a crash can be looked into without a computer.
     * An app's logcat only shows the app's own lines (with what is still in the buffer from the run before, so a
     * crash shows up on the next start too); the file is replaced on each start.
     */
    private void keepLog(String saves) {
        if (saves == null || saves.isEmpty()) return;
        final File log = new File(new File(saves).getParentFile(), "last-run.log");
        Thread t = new Thread(() -> {
            try {
                Process p = new ProcessBuilder("logcat", "-v", "time", "-b", "main", "-b", "system", "-b", "crash")
                    .redirectErrorStream(true).start();
                try (InputStream in = p.getInputStream(); OutputStream out = new FileOutputStream(log)) {
                    byte[] buf = new byte[8192];
                    for (int n; (n = in.read(buf)) > 0; ) { out.write(buf, 0, n); out.flush(); }
                }
            } catch (Exception ignored) { }
        }, "porthub-log");
        t.setDaemon(true);
        t.start();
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

    @Override protected void onDestroy() {
        if (player23 != null) call23("destroy", new Class<?>[0]);
        else if (player != null) { if (modern) player.destroy(); else player.quit(); }
        super.onDestroy();
    }
    @Override protected void onPause() {
        super.onPause(); resumed = false;
        if (touchOverlay != null) touchOverlay.releaseAll();
        if (player23 != null) call23("pause", new Class<?>[0]); else if (player != null) player.pause();
    }
    @Override protected void onResume() {
        super.onResume(); resumed = true;
        if (player23 != null) call23("resume", new Class<?>[0]); else if (player != null) player.resume();
    }
    @Override protected void onStart() { super.onStart(); if (player != null && !modern && !legacy5) player.start(); }
    @Override protected void onStop() { super.onStop(); if (player != null && !modern && !legacy5) player.stop(); }
    @Override public void onLowMemory() {
        super.onLowMemory();
        if (player23 != null) trim23("Critical"); else if (player != null && !legacy5) player.lowMemory();
    }

    @Override public void onTrimMemory(int level) {
        super.onTrimMemory(level);
        if (player23 != null) {
            if (level == TRIM_MEMORY_RUNNING_MODERATE) trim23("Medium");
            else if (level == TRIM_MEMORY_RUNNING_LOW) trim23("High");
            else if (level == TRIM_MEMORY_RUNNING_CRITICAL) trim23("Critical");
        } else if (level == TRIM_MEMORY_RUNNING_CRITICAL && player != null && !legacy5) player.lowMemory();
    }

    @Override public void onConfigurationChanged(Configuration c) {
        super.onConfigurationChanged(c);
        if (player23 != null) call23("configurationChanged", new Class<?>[] { Configuration.class }, c);
        else if (player != null) player.configurationChanged(c);
    }

    @Override public void onWindowFocusChanged(boolean focus) {
        super.onWindowFocusChanged(focus);
        if (player23 != null) call23("windowFocusChanged", new Class<?>[] { boolean.class }, focus);
        else if (player != null) player.windowFocusChanged(focus);
    }

    private void initVirtualMouse() {
        if (virtualMouseX < 0f && view != null && view.getWidth() > 0 && view.getHeight() > 0) {
            virtualMouseX = view.getWidth() * 0.5f;
            virtualMouseY = view.getHeight() * 0.5f;
        }
    }

    void sendKey(int keyCode, boolean down) {
        long now = android.os.SystemClock.uptimeMillis();
        int action = down ? KeyEvent.ACTION_DOWN : KeyEvent.ACTION_UP;
        KeyEvent ev = new KeyEvent(
            now, now, action, keyCode, 0, 0,
            android.view.KeyCharacterMap.VIRTUAL_KEYBOARD, 0,
            KeyEvent.FLAG_FROM_SYSTEM,
            InputDevice.SOURCE_KEYBOARD
        );
        if (player23 != null) {
            if (down) view.onKeyDown(keyCode, ev);
            else view.onKeyUp(keyCode, ev);
        } else if (modern) {
            if (player != null) {
                if (down) player.onKeyDown(keyCode, ev);
                else player.onKeyUp(keyCode, ev);
            }
        } else {
            inject(ev);
        }
    }

    void moveMouseBy(float dx, float dy) {
        try {
            if (view == null || view.getWidth() <= 0 || view.getHeight() <= 0) return;
            initVirtualMouse();
            virtualMouseX += dx;
            virtualMouseY = Math.max(1f, Math.min(view.getHeight() - 1f, virtualMouseY + dy));
            long now = android.os.SystemClock.uptimeMillis();
            MotionEvent.PointerProperties pp = new MotionEvent.PointerProperties();
            pp.id = 0;
            pp.toolType = MotionEvent.TOOL_TYPE_MOUSE;
            MotionEvent.PointerCoords pc = new MotionEvent.PointerCoords();
            pc.x = virtualMouseX;
            pc.y = virtualMouseY;
            pc.pressure = 0f;
            pc.size = 1f;
            MotionEvent ev = MotionEvent.obtain(
                now, now,
                MotionEvent.ACTION_HOVER_MOVE,
                1, new MotionEvent.PointerProperties[] { pp },
                new MotionEvent.PointerCoords[] { pc },
                0, 0, 1f, 1f, 0, 0,
                InputDevice.SOURCE_MOUSE, 0
            );
            if (player23 != null) view.onGenericMotionEvent(ev);
            else if (modern && player != null) player.onGenericMotionEvent(ev);
            else inject(ev);
            ev.recycle();
        } catch (Throwable ignored) { }
    }

    void sendMouseButton(int button, boolean down) {
        try {
            initVirtualMouse();
            long now = android.os.SystemClock.uptimeMillis();
            MotionEvent.PointerProperties pp = new MotionEvent.PointerProperties();
            pp.id = 0;
            pp.toolType = MotionEvent.TOOL_TYPE_MOUSE;
            MotionEvent.PointerCoords pc = new MotionEvent.PointerCoords();
            pc.x = virtualMouseX >= 0f ? virtualMouseX : 500f;
            pc.y = virtualMouseY >= 0f ? virtualMouseY : 300f;
            pc.pressure = down ? 1f : 0f;
            pc.size = 1f;
            MotionEvent ev = MotionEvent.obtain(
                now, now,
                down ? MotionEvent.ACTION_DOWN : MotionEvent.ACTION_UP,
                1, new MotionEvent.PointerProperties[] { pp },
                new MotionEvent.PointerCoords[] { pc },
                0, down ? button : 0, 1f, 1f, 0, 0,
                InputDevice.SOURCE_MOUSE, 0
            );
            inject(ev);
            ev.recycle();
        } catch (Throwable ignored) { }
    }

    private boolean inject(InputEvent e) {
        if (player23 != null) return (Boolean) call23("injectEvent", new Class<?>[] { InputEvent.class }, e);
        return player != null && player.injectEvent(e);
    }

    /** "padFallback=off": drop the keys Android makes from gamepad buttons the player didn't take (Start → Enter). */
    private Boolean noPadFallback;

    @Override public boolean dispatchKeyEvent(KeyEvent e) {
        if ((e.getFlags() & KeyEvent.FLAG_FALLBACK) != 0 && (e.getSource() & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD) {
            if (noPadFallback == null) noPadFallback = "off".equals(property("padFallback"));
            if (noPadFallback) return true;
        }
        if (e.getAction() == KeyEvent.ACTION_MULTIPLE) return inject(e);
        return super.dispatchKeyEvent(e);
    }
    // Unity 2023: events go to the player's frame layout
    @Override public boolean onKeyUp(int code, KeyEvent e) { return player23 != null ? view.onKeyUp(code, e) : modern ? player != null && player.onKeyUp(code, e) : inject(e); }
    @Override public boolean onKeyDown(int code, KeyEvent e) { return player23 != null ? view.onKeyDown(code, e) : modern ? player != null && player.onKeyDown(code, e) : inject(e); }
    @Override public boolean onTouchEvent(MotionEvent e) { return player23 != null ? view.onTouchEvent(e) : modern ? player != null && player.onTouchEvent(e) : inject(e); }
    /**
     * "hatDpad=on": pads whose D-pad reports a hat axis (the Retroid's) also send D-pad key presses. Unity's Android
     * gamepad state carries the D-pad as key codes, which is what the IL2CPP loader's gamepad layout reads.
     */
    private Boolean hatDpad;
    private int hatX, hatY;
    @Override public boolean dispatchGenericMotionEvent(MotionEvent e) {
        if (hatDpad == null) hatDpad = "on".equals(property("hatDpad"));
        if (hatDpad && (e.getSource() & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK && e.getAction() == MotionEvent.ACTION_MOVE) {
            int x = Math.round(e.getAxisValue(MotionEvent.AXIS_HAT_X)), y = Math.round(e.getAxisValue(MotionEvent.AXIS_HAT_Y));
            if (x != hatX) { hatKey(e, hatX, KeyEvent.KEYCODE_DPAD_LEFT, KeyEvent.KEYCODE_DPAD_RIGHT, x); hatX = x; }
            if (y != hatY) { hatKey(e, hatY, KeyEvent.KEYCODE_DPAD_UP, KeyEvent.KEYCODE_DPAD_DOWN, y); hatY = y; }
        }
        return super.dispatchGenericMotionEvent(e);
    }
    private void hatKey(MotionEvent e, int old, int neg, int pos, int now) {
        long t = e.getEventTime();
        if (old != 0) dispatchKeyEvent(new KeyEvent(t, t, KeyEvent.ACTION_UP, old < 0 ? neg : pos, 0, 0, e.getDeviceId(), 0, 0, InputDevice.SOURCE_GAMEPAD));
        if (now != 0) dispatchKeyEvent(new KeyEvent(t, t, KeyEvent.ACTION_DOWN, now < 0 ? neg : pos, 0, 0, e.getDeviceId(), 0, 0, InputDevice.SOURCE_GAMEPAD));
    }
    @Override public boolean onGenericMotionEvent(MotionEvent e) { return player23 != null ? view.onGenericMotionEvent(e) : modern ? player != null && player.onGenericMotionEvent(e) : inject(e); }
}
