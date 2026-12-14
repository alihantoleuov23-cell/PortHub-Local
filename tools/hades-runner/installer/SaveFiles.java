package dev.porthub.hadesprobe;

import java.io.*;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.*;

public final class SaveFiles {
    public interface Snapshot { void write(Map<String, File> files) throws IOException; }
    public static final int LIMIT = 16 * 1024 * 1024;

    public static Map<String, File> profiles(File dir) throws IOException {
        Map<String, File> result = new LinkedHashMap<>();
        for (int slot = 1; slot <= 4; slot++) {
            String name = "Profile" + slot + ".sav";
            File file = new File(dir, name);
            if (!file.getAbsoluteFile().equals(file.getCanonicalFile())) throw new IOException("Invalid profile path");
            if (file.isFile()) result.put(name, file);
        }
        return result;
    }

    // Stage and validate the entire selection before publishing backups or changing any slot.
    public static int install(File dir, Map<String, InputStream> selection, boolean firstRun, Snapshot backup)
            throws IOException {
        Files.createDirectories(dir.toPath());
        Map<String, File> existing = profiles(dir);
        if (firstRun && !existing.isEmpty()) return 0;
        Map<String, File> staged = new LinkedHashMap<>(), originals = new LinkedHashMap<>();
        List<String> changed = new ArrayList<>();
        try {
            for (Map.Entry<String, InputStream> entry : selection.entrySet()) {
                String name = entry.getKey();
                if (!name.matches("Profile[1-4]\\.sav")) throw new IOException("Invalid slot");
                File tmp = File.createTempFile("incoming", ".tmp", dir);
                staged.put(name, tmp);
                InputStream input = entry.getValue();
                try (FileOutputStream out = new FileOutputStream(tmp)) {
                    byte[] buf = new byte[65536];
                    int count = 0;
                    for (int n; (n = input.read(buf)) != -1;) {
                        if ((count += n) > LIMIT) throw new IOException("Save too large");
                        out.write(buf, 0, n);
                    }
                    out.getFD().sync();
                }
                try (DataInputStream in = new DataInputStream(new FileInputStream(tmp))) {
                    if (tmp.length() < 32 || in.readInt() != 0x53474231) throw new IOException("Invalid Hades save");
                }
                if (existing.containsKey(name)) {
                    File original = File.createTempFile("previous", ".tmp", dir);
                    originals.put(name, original);
                    Files.copy(existing.get(name).toPath(), original.toPath(), StandardCopyOption.REPLACE_EXISTING);
                }
            }
            if (!originals.isEmpty()) backup.write(originals);
            try {
                for (String name : staged.keySet()) {
                    replace(staged.get(name), new File(dir, name));
                    changed.add(name);
                }
            } catch (IOException failure) {
                for (String name : changed) {
                    File target = new File(dir, name);
                    if (originals.containsKey(name)) replace(originals.get(name), target);
                    else Files.delete(target.toPath());
                }
                throw failure;
            }
            return changed.size();
        } finally {
            for (File file : staged.values()) file.delete();
            for (File file : originals.values()) file.delete();
        }
    }

    private static void replace(File from, File to) throws IOException {
        Files.move(from.toPath(), to.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
    }
}
