package io.github.spreadfirestudio.dxxreality;

import android.app.PendingIntent;
import android.content.Intent;
import android.os.Bundle;
import android.os.Process;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;

import java.io.File;
import java.io.FileWriter;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

import org.libsdl.app.SDLActivity;

/**
 * DXX-Reality's activity: SDL2's SDLActivity with the paths and options
 * D1X-Rebirth needs on the Quest.
 *
 * Game data (descent.hog, descent.pig) lives in the app's external files
 * directory, /sdcard/Android/data/<the app's ID>/files/ (the release:
 * io.github.spreadfirestudio.dxxreality; test builds end in .test), where
 * the setup tool copies it. Rebirth's settings, pilot files and
 * gamelog.txt are written to the same directory.
 *
 * Build 120 (playtest: launched from the headset, the game "sometimes ...
 * just stays on the pre-loading screen but the game never actually loads",
 * until force-quit and tried again): after the game ends from its own menu,
 * SDL finishes the activity but Android keeps the process, and the next
 * launch ran the game again in it: SDL2 and Rebirth aren't made to start
 * twice in one process (the VR code kept the last run's ended session, and
 * no frame was ever shown). Now the process ends with the activity
 * (onDestroy), and should a launch still find the game run before in its
 * process, it starts afresh in a new one. Each launch and close is noted in
 * launches.log (beside the session log; the native side adds its steps), so
 * a launch that hangs can be seen afterwards.
 */
public class DescentActivity extends SDLActivity {
    private static final String TAG = "DescentQuest";
    private static final long LAUNCHES_LOG_MOST = 32 * 1024;

    /** The game was started in this process (set in onCreate). */
    private static boolean sGameStarted;

    private String dataDir;
    /** Where the game reads descent.hog and descent.pig (build 151): the
     *  data directory, or its shareware/ folder. */
    private String hogDir;
    /** The free shareware is what's played (build 151). */
    private boolean shareware;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        File dir = getExternalFilesDir(null);
        if (dir == null) {
            dir = getFilesDir();
        }
        dataDir = dir.getAbsolutePath() + "/";

        // The game files first (release 1.0): without them the game can't
        // start, and Rebirth's own message would go where no one sees it in
        // the headset. A plain window says what's missing instead
        // (MissingFilesActivity, its own process, so it stays when this one
        // ends), and the game isn't started.
        // (Build 151) The free shareware, fetched by the welcome window into
        // shareware/: used only while this folder has neither of the game's
        // files, so the player's own copy, once added, always wins, and a copy
        // half-made (one file there) gets the message, never the shareware.
        hogDir = dataDir;
        boolean offerShareware = false;
        String missing = checkGameFiles(dir);
        if (missing != null && !anyGameFile(dir)) {
            if (Shareware.installed(dir)) {
                hogDir = Shareware.folder(dir).getAbsolutePath() + "/";
                shareware = true;
                missing = null;
            } else {
                offerShareware = true;
            }
        }
        if (missing != null) {
            Log.w(TAG, "game files: " + missing + "; showing the message");
            noteLaunch("launch: game files: " + missing + "; the message shown"
                    + (offerShareware ? " (with the shareware offered)" : "") + ", the game not started");
            super.onCreate(savedInstanceState);
            showMissingFiles(missing, offerShareware);
            finish();
            return;
        }

        if (sGameStarted) {
            // The game ran in this process before: a fresh process instead.
            Log.w(TAG, "the game ran in this process before: starting it in a fresh one");
            noteLaunch("launch: the game ran in this process (" + Process.myPid() + ") before: starting it in a fresh one");
            Intent intent = new Intent(this, DescentActivity.class);
            intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
            startActivity(intent);
            Process.killProcess(Process.myPid());
            System.exit(0);
            return;
        }
        sGameStarted = true;

        try {
            // Where Rebirth keeps its settings, pilots and gamelog.txt.
            Os.setenv("D1X_REBIRTH_HOME", dataDir, true);
        } catch (ErrnoException e) {
            Log.e(TAG, "setenv failed", e);
        }

        Log.i(TAG, "DXX-Reality " + BuildConfig.VERSION_NAME + ", data directory " + dataDir);
        if (shareware) {
            Log.i(TAG, "the free shareware (" + Shareware.FOLDER + "/): no game files of the player's own here");
        } else {
            Log.i(TAG, "descent.hog " + describe(new File(dir, "descent.hog"))
                    + ", descent.pig " + describe(new File(dir, "descent.pig")));
        }
        File[] files = dir.listFiles();
        StringBuilder addons = new StringBuilder();
        if (files != null) {
            for (File f : files) {
                if (f.getName().toLowerCase().endsWith(".dxa")) {
                    addons.append(addons.length() > 0 ? ", " : "").append(f.getName())
                            .append(" (").append(f.length()).append(" bytes)");
                }
            }
        }
        Log.i(TAG, "add-ons: " + (addons.length() > 0 ? addons : "none"));
        noteLaunch("launch: " + BuildConfig.VERSION_NAME + ", a fresh process (" + Process.myPid() + ")"
                + (shareware ? ", the free shareware" : ""));

        super.onCreate(savedInstanceState);
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        // The process ends with the activity, so the next launch starts in a
        // fresh one.
        Log.i(TAG, "closed: ending the process");
        noteLaunch("closed: the process ended (" + Process.myPid() + ")");
        System.exit(0);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        notifyGoWindowFocus(hasFocus);
        if (BuildConfig.GO_BUILD && hasFocus && !mIsResumedCalled) {
            resumeNativeThread();
        }
    }

    @Override
    protected void onPause() {
        notifyGoWindowFocus(false);
        super.onPause();
    }

    private void notifyGoWindowFocus(boolean hasFocus) {
        if (!BuildConfig.GO_BUILD) {
            return;
        }
        try {
            nativeGoWindowFocusChanged(hasFocus);
        } catch (UnsatisfiedLinkError e) {
            Log.w(TAG, "the Go window focus listener is not ready", e);
        }
    }

    private static native void nativeGoWindowFocusChanged(boolean hasFocus);

    @Override
    protected String[] getArguments() {
        return new String[] {
            "-hogdir", hogDir != null ? hogDir : dataDir,
            "-nomovies",
            "-verbose",
            "-safelog",
        };
    }

    /**
     * The missing-files window, opened the way Meta's guide gives for
     * leaving an immersive app for a panel: back to Home, which then opens
     * it ("extra_launch_in_home_pending_intent"). If that can't be done, the
     * window is opened straight away.
     */
    private void showMissingFiles(String problem, boolean offerShareware) {
        Intent message = new Intent(this, MissingFilesActivity.class);
        message.setAction(Intent.ACTION_MAIN);
        message.putExtra(MissingFilesActivity.EXTRA_PROBLEM, problem);
        message.putExtra(MissingFilesActivity.EXTRA_SHAREWARE, offerShareware);
        message.putExtra(MissingFilesActivity.EXTRA_FOLDER, "Android/data/" + getPackageName() + "/files");
        message.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        try {
            PendingIntent pending = PendingIntent.getActivity(this, 0, message,
                    PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
            Intent home = new Intent(Intent.ACTION_MAIN);
            home.addCategory(Intent.CATEGORY_HOME);
            home.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            home.putExtra("extra_launch_in_home_pending_intent", pending);
            startActivity(home);
        } catch (RuntimeException e) {
            Log.w(TAG, "the window by way of Home failed (" + e + "): opened straight away");
            try {
                startActivity(message);
            } catch (RuntimeException e2) {
                Log.e(TAG, "the missing-files window couldn't be opened", e2);
            }
        }
    }

    /**
     * The game files in the data directory: null if both are there and look
     * right, else what is wrong, in a few words ("descent.hog is missing",
     * "descent.pig and descent.hog are missing", "descent.hog isn't a
     * Descent file"). Names copied in capitals (DESCENT.HOG) are renamed to
     * the lower case the game looks for.
     */
    private static String checkGameFiles(File dir) {
        String[] names = {"descent.hog", "descent.pig"};
        File[] found = new File[names.length];
        StringBuilder gone = new StringBuilder();
        int goneCount = 0;
        for (int i = 0; i < names.length; i++) {
            File f = new File(dir, names[i]);
            if (!f.exists()) {
                // Another case (DESCENT.HOG): renamed to the lower case the
                // game looks for; if that fails, used as it is (the game's
                // file lookups ignore case).
                File[] all = dir.listFiles();
                if (all != null) {
                    for (File other : all) {
                        if (other.getName().equalsIgnoreCase(names[i])) {
                            if (other.renameTo(f)) {
                                Log.i(TAG, "renamed " + other.getName() + " to " + names[i]);
                            } else {
                                f = other;
                            }
                            break;
                        }
                    }
                }
            }
            found[i] = f;
            if (!f.isFile() || f.length() == 0) {
                gone.append(goneCount > 0 ? " and " : "").append(names[i]);
                goneCount++;
            }
        }
        if (goneCount > 0) {
            return gone + (goneCount > 1 ? " are missing" : " is missing");
        }
        // A Descent hog file starts "DHF"; anything else (a damaged copy, a
        // different game's file) won't load.
        try (RandomAccessFile hog = new RandomAccessFile(found[0], "r")) {
            byte[] head = new byte[3];
            if (hog.read(head) != 3 || head[0] != 'D' || head[1] != 'H' || head[2] != 'F') {
                return "descent.hog isn't a Descent game file";
            }
        } catch (IOException e) {
            // Not readable from here: left to the game, which says more if
            // it can't read it either.
            Log.w(TAG, "descent.hog: not readable here (" + e + "); the game started anyway");
        }
        if (found[1].length() < 100000) {
            return "descent.pig isn't a Descent game file";
        }
        return null;
    }

    /**
     * Either game file in the data directory, in any letter case and even
     * if empty (build 151): the player has begun putting their own copy
     * there, so the shareware stays out of it.
     */
    private static boolean anyGameFile(File dir) {
        File[] all = dir.listFiles();
        if (all == null) {
            return false;
        }
        for (File f : all) {
            String name = f.getName();
            if (name.equalsIgnoreCase("descent.hog") || name.equalsIgnoreCase("descent.pig")) {
                return true;
            }
        }
        return false;
    }

    private static String describe(File f) {
        return f.exists() ? "found (" + f.length() + " bytes)" : "MISSING";
    }

    /** A line in launches.log, the time first; the file kept small. */
    private void noteLaunch(String line) {
        if (dataDir == null) {
            return;
        }
        File log = new File(dataDir, "launches.log");
        try {
            if (log.length() > LAUNCHES_LOG_MOST) {
                // Keep the newer half.
                byte[] tail = new byte[(int) (LAUNCHES_LOG_MOST / 2)];
                try (RandomAccessFile f = new RandomAccessFile(log, "r")) {
                    f.seek(log.length() - tail.length);
                    f.readFully(tail);
                }
                int start = 0;
                while (start < tail.length && tail[start] != '\n') {
                    start++;
                }
                try (java.io.FileOutputStream out = new java.io.FileOutputStream(log, false)) {
                    out.write(tail, Math.min(start + 1, tail.length), tail.length - Math.min(start + 1, tail.length));
                }
            }
            String stamp = new SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.US).format(new Date());
            try (FileWriter w = new FileWriter(log, true)) {
                w.write(stamp + " " + line + "\n");
            }
        } catch (IOException e) {
            Log.w(TAG, "launches.log: " + e);
        }
    }
}
