package io.github.iamwilmar.mhriseport;

import android.content.Context;

import java.io.File;
import java.io.FileWriter;
import java.io.PrintWriter;
import java.io.StringWriter;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

// The app's crash log: uncaught Java exceptions go to <data folder>/crash_log.txt, next to the
// game's own log.txt (which the native loader writes). Native crashes keep their system
// tombstones; this catches everything the Java side dies of, including deaths before the game
// opens. Installed by SetupActivity and GameActivity.
final class CrashLog {

    static void install(Context c) {
        Thread.UncaughtExceptionHandler prev = Thread.getDefaultUncaughtExceptionHandler();
        Thread.setDefaultUncaughtExceptionHandler((thread, e) -> {
            try {
                write(c, thread, e);
            } catch (Throwable ignored) {
                // the log is best-effort; never turn a crash handler into a second crash
            }
            if (prev != null) prev.uncaughtException(thread, e);
        });
    }

    // Where the data folder is (the start screen remembers it in filesDir/carpeta.txt); without it,
    // or if it is gone, the app's own files dir takes it.
    private static File folder(Context c) {
        try {
            String path = new String(java.nio.file.Files.readAllBytes(
                    new File(c.getFilesDir(), "carpeta.txt").toPath())).trim();
            File data = path.isEmpty() ? null : new File(path);
            if (data != null && data.isDirectory()) return data;
        } catch (Exception ignored) {
            // no data folder yet: fall through
        }
        return c.getFilesDir();
    }

    static void write(Context c, Thread thread, Throwable e) {
        StringWriter stack = new StringWriter();
        e.printStackTrace(new PrintWriter(stack));
        String line = String.format(Locale.ROOT, "==== %s  thread=%s ====\n%s\n",
                new SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.ROOT).format(new Date()),
                thread != null ? thread.getName() : "?", stack);
        File log = new File(folder(c), "crash_log.txt");
        try (FileWriter w = new FileWriter(log, true)) {
            w.write(line);
        } catch (Exception ignored) {
            // last resort: nothing else to try
        }
    }
}
