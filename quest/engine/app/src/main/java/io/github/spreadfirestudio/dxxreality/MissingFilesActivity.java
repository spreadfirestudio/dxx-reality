package io.github.spreadfirestudio.dxxreality;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Typeface;
import android.os.Bundle;
import android.util.Log;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.IOException;

/**
 * The message shown in the headset when the game files aren't there
 * (release 1.0): which file is missing or not recognized, where the files
 * go, and how to put them there (the setup tool, dxx-reality.net). A plain
 * Android window, which the headset shows as a panel: the game itself needs
 * the files even to draw its own text. DescentActivity starts it instead of
 * the game; it runs in its own process (the manifest), so it stays when the
 * game's process ends.
 *
 * Build 151 (December 20): when the headset has no game files at all, it's
 * the welcome instead, and offers the free 1994 shareware first: one button
 * downloads it (Shareware.java) and starts the game; the player's own copy
 * comes second, with the same steps as before. A failed download says why
 * and can be tried again; nothing of the player's is touched either way.
 */
public class MissingFilesActivity extends Activity {
    private static final String TAG = "DescentQuest";
    static final String EXTRA_PROBLEM = "problem";
    static final String EXTRA_FOLDER = "folder";
    static final String EXTRA_SHAREWARE = "shareware";

    private Button download;
    private ProgressBar bar;
    private TextView status;
    private boolean downloading;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        String problem = getIntent().getStringExtra(EXTRA_PROBLEM);
        String folder = getIntent().getStringExtra(EXTRA_FOLDER);
        boolean offerShareware = getIntent().getBooleanExtra(EXTRA_SHAREWARE, false);
        if (problem == null) {
            problem = "the game files are missing";
        }
        if (folder == null) {
            folder = "Android/data/" + getPackageName() + "/files";
        }

        LinearLayout column = new LinearLayout(this);
        column.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(32);
        column.setPadding(pad, pad, pad, pad);

        if (offerShareware) {
            column.addView(text("Welcome to DXX-Reality", 28, true));
            column.addView(text("Descent, remastered for VR.", 18, false));

            column.addView(text("Play the free shareware", 22, true));
            column.addView(text(
                    "The first seven levels of Descent, as the shareware first released on "
                    + "December 24, 1994. No purchase needed. DXX-Reality downloads the original "
                    + "shareware from the sites the DXX-Rebirth project points to, with DXX-Rebirth's "
                    + "high-resolution menus and fonts (" + Shareware.DOWNLOAD_SIZE_TEXT + " in all), "
                    + "checks them, and keeps them on this headset.", 18, false));
            download = new Button(this);
            download.setText("Download and play free (" + Shareware.DOWNLOAD_SIZE_TEXT + ")");
            download.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20);
            download.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    startDownload();
                }
            });
            LinearLayout.LayoutParams downloadPlace = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            downloadPlace.topMargin = dp(16);
            column.addView(download, downloadPlace);
            bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
            bar.setMax(1000);
            bar.setVisibility(View.GONE);
            LinearLayout.LayoutParams barPlace = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            barPlace.topMargin = dp(12);
            column.addView(bar, barPlace);
            status = text("", 16, false);
            status.setVisibility(View.GONE);
            column.addView(status);

            column.addView(text("Already own Descent?", 22, true));
            column.addView(text(
                    "Add your own game files to play the full campaign: all 30 levels and "
                    + "every weapon. Connect the headset to your Windows PC with a USB-C data "
                    + "cable, then run Setup from the DXX-Reality download. It finds your copy "
                    + "of Descent (Steam or GOG) and copies the files for you. Then start "
                    + "DXX-Reality again.", 18, false));
        } else {
            column.addView(text("DXX-Reality needs your Descent game files", 26, true));
            column.addView(text(
                    "DXX-Reality plays the original Descent from your own copy of the game. "
                    + "It needs two files from your Descent folder, descent.hog and descent.pig, "
                    + "and on this headset " + problem + ".", 18, false));
            column.addView(text("To add them", 20, true));
            column.addView(text(
                    "Connect the headset to your Windows PC with a USB-C data cable, then run "
                    + "Setup from the DXX-Reality download. It finds your copy of Descent and "
                    + "copies the files for you. Then start DXX-Reality again.", 18, false));
        }
        column.addView(text(
                "The files go in this folder on the headset:\n" + folder, 16, false));
        column.addView(text("Help and downloads: dxx-reality.net", 18, false));

        Button close = new Button(this);
        close.setText("Close");
        close.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
        close.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                finishAndRemoveTask();
            }
        });
        LinearLayout.LayoutParams buttonPlace = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        buttonPlace.gravity = Gravity.END;
        buttonPlace.topMargin = dp(24);
        column.addView(close, buttonPlace);

        ScrollView scroll = new ScrollView(this);
        scroll.addView(column);
        setContentView(scroll);
    }

    /** The shareware's download on a worker thread; the window follows it. */
    private void startDownload() {
        if (downloading) {
            return;
        }
        downloading = true;
        download.setEnabled(false);
        bar.setVisibility(View.VISIBLE);
        bar.setIndeterminate(true);
        status.setVisibility(View.VISIBLE);
        status.setText("Starting the download...");
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        File dir = getExternalFilesDir(null);
        final File dataDir = dir != null ? dir : getFilesDir();
        new Thread(new Runnable() {
            @Override
            public void run() {
                try {
                    final String host = Shareware.download(dataDir, new Shareware.Progress() {
                        @Override
                        public void update(final String what, final float fraction) {
                            runOnUiThread(new Runnable() {
                                @Override
                                public void run() {
                                    status.setText(what);
                                    if (fraction < 0) {
                                        bar.setIndeterminate(true);
                                    } else {
                                        bar.setIndeterminate(false);
                                        bar.setProgress(Math.round(fraction * 1000));
                                    }
                                }
                            });
                        }
                    });
                    Log.i(TAG, "the shareware: downloaded from " + host + " and checked");
                    // (Build 154) The high-resolution menus and fonts too, if
                    // they can be had: the game starts either way.
                    boolean hires = Shareware.addHiresPack(dataDir, new Shareware.Progress() {
                        @Override
                        public void update(final String what, final float fraction) {
                            runOnUiThread(new Runnable() {
                                @Override
                                public void run() {
                                    status.setText(what);
                                    if (fraction < 0) {
                                        bar.setIndeterminate(true);
                                    } else {
                                        bar.setIndeterminate(false);
                                        bar.setProgress(Math.round(fraction * 1000));
                                    }
                                }
                            });
                        }
                    });
                    Log.i(TAG, "the high-resolution menus: " + (hires ? "added" : "not added (there already, or not reachable)"));
                    runOnUiThread(new Runnable() {
                        @Override
                        public void run() {
                            finished();
                        }
                    });
                } catch (final IOException e) {
                    Log.w(TAG, "the shareware: the download failed: " + e.getMessage());
                    runOnUiThread(new Runnable() {
                        @Override
                        public void run() {
                            failed(e.getMessage());
                        }
                    });
                }
            }
        }, "shareware download").start();
    }

    private void finished() {
        downloading = false;
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        bar.setIndeterminate(false);
        bar.setProgress(1000);
        status.setText("Ready. Starting Descent...");
        try {
            Intent game = new Intent(this, DescentActivity.class);
            game.setAction(Intent.ACTION_MAIN);
            game.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
            startActivity(game);
            finishAndRemoveTask();
        } catch (RuntimeException e) {
            Log.w(TAG, "the shareware: the game couldn't be started from here", e);
            status.setText("Ready. Close this window and start DXX-Reality again from your library.");
        }
    }

    private void failed(String why) {
        downloading = false;
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        bar.setVisibility(View.GONE);
        download.setEnabled(true);
        download.setText("Try again");
        status.setText("The shareware couldn't be downloaded. Check that the headset is "
                + "connected to the internet, then try again.\n(" + why + ")");
    }

    private TextView text(String s, int sizeSp, boolean heading) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sizeSp);
        if (heading) {
            t.setTypeface(Typeface.DEFAULT_BOLD);
        }
        t.setPadding(0, heading ? dp(16) : dp(8), 0, 0);
        return t;
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }
}
