package dev.porthub.hadesprobe;

import android.content.*;
import android.database.Cursor;
import android.net.Uri;
import android.os.*;
import java.io.*;
import java.util.*;

// Only the PortHub installation named in this locally built APK may request a transfer.
public final class SaveProvider extends ContentProvider {
    private String host;
    static boolean gameStarted;

    @Override public boolean onCreate() {
        try (BufferedReader reader = new BufferedReader(new InputStreamReader(
                getContext().getAssets().open("install/authority")))) {
            String authority = Uri.parse(reader.readLine()).getAuthority();
            if (authority != null && authority.endsWith(".hades.files"))
                host = authority.substring(0, authority.length() - ".hades.files".length());
            return host != null;
        } catch (IOException e) { return false; }
    }

    @Override public Bundle call(String method, String arg, Bundle extras) {
        if (host == null || !host.equals(getCallingPackage())) throw new SecurityException();
        long token = Binder.clearCallingIdentity();
        Bundle result = new Bundle();
        Map<String, InputStream> streams = new LinkedHashMap<>();
        try {
            File dir = new File(getContext().getFilesDir().getCanonicalFile(), "Users/Player/AppData/LocalLow/Saved Games/Hades");
            synchronized (SaveProvider.class) {
                if (gameStarted) throw new IOException("Quit Hades completely before transferring saves.");
                if ("export".equals(method)) {
                    Map<String, File> files = SaveFiles.profiles(dir);
                    if (files.isEmpty()) throw new IOException("No local saves yet. Reach an autosave first.");
                    snapshot(files, extras);
                    result.putString("message", "Exported to Files → PortHub Saves");
                } else if ("import".equals(method) || "first".equals(method)) {
                    for (String name : extras.keySet()) {
                        if (name.startsWith("out:")) continue;
                        ParcelFileDescriptor fd = extras.getParcelable(name);
                        streams.put(name, new ParcelFileDescriptor.AutoCloseInputStream(fd));
                    }
                    if (streams.isEmpty()) throw new IOException("No saves selected");
                    int count = SaveFiles.install(dir, streams, "first".equals(method),
                        files -> {
                            snapshot(files, extras);
                            result.putString("backup", "Files → PortHub Saves");
                        });
                    result.putString("message", count == 0 ? "Kept existing saves" :
                        "Imported " + count + (count == 1 ? " save" : " saves") + (result.containsKey("backup") ?
                        ". Previous saves in " + result.getString("backup") : ""));
                } else throw new IllegalArgumentException();
            }
        } catch (IOException e) {
            result.putString("error", e.getMessage() == null ? "Save transfer failed" : e.getMessage());
        } finally {
            for (InputStream input : streams.values()) try { input.close(); } catch (IOException ignored) {}
            if (extras != null) for (String name : extras.keySet()) {
                ParcelFileDescriptor fd = extras.getParcelable(name);
                if (fd != null) try { fd.close(); } catch (IOException ignored) {}
            }
            Binder.restoreCallingIdentity(token);
        }
        return result;
    }

    private static void snapshot(Map<String, File> files, Bundle extras) throws IOException {
        for (Map.Entry<String, File> entry : files.entrySet()) {
            ParcelFileDescriptor fd = extras.getParcelable("out:" + entry.getKey());
            if (fd == null) throw new IOException("Update PortHub to back up saves");
            try (FileOutputStream out = new ParcelFileDescriptor.AutoCloseOutputStream(fd)) {
                long written = java.nio.file.Files.copy(entry.getValue().toPath(), out);
                if (written == 0 || written != entry.getValue().length()) throw new IOException("Incomplete backup");
                out.getFD().sync();
            }
        }
    }

    @Override public Cursor query(Uri u, String[] p, String s, String[] a, String o) { throw new UnsupportedOperationException(); }
    @Override public String getType(Uri u) { return null; }
    @Override public Uri insert(Uri u, ContentValues v) { throw new UnsupportedOperationException(); }
    @Override public int update(Uri u, ContentValues v, String s, String[] a) { throw new UnsupportedOperationException(); }
    @Override public int delete(Uri u, String s, String[] a) { throw new UnsupportedOperationException(); }
}
