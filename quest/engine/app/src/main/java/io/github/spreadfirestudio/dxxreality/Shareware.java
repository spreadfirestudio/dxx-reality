package io.github.spreadfirestudio.dxxreality;

import java.io.BufferedInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.Locale;
import java.util.zip.GZIPInputStream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * The free 1994 shareware of Descent (its first seven levels), fetched at
 * the player's request (build 151, December 20): the welcome window's
 * button (MissingFilesActivity) when the headset has no game files.
 *
 * Kept apart from the player's own game files: in shareware/ inside the
 * game's folder, as descent.hog and descent.pig of the shareware v1.4,
 * checked byte for byte (their SHA-256, the same Setup knows). The game uses
 * it only while the main folder has neither descent.hog nor descent.pig
 * (DescentActivity), so copying the full game in later (Setup, SideQuest)
 * takes over without touching it, and nothing here ever writes outside
 * shareware/.
 *
 * Where it comes from: the archive the DXX-Rebirth project points players
 * to (its INSTALL.markdown links icculus.org's), then the Internet Archive's
 * copy of it, tried in that order, and (build 158) both once more, as a
 * busy host often answers the second time (the Internet Archive answered
 * 503 "Temporarily Offline", then the file, on December 20); whichever
 * archive arrives, only the two files are taken from it, and only if both
 * match. HTTPS only; nothing else is sent or kept. (Until build 157 the
 * DXX-Rebirth website's zip came second: gone, 404, on December 20.)
 */
final class Shareware {
    static final String FOLDER = "shareware";

    static final long HOG_SIZE = 2339773L;
    static final long PIG_SIZE = 5092871L;
    static final String HOG_SHA256 = "26d1e31e7709dfe6dddf17ccd37f5c82e866dce49a0faf07e90ba3213b288eab";
    static final String PIG_SHA256 = "b67865e513452a35887a20270d17fdfb5af1a2edaaae247bc523489f1d84f9ac";

    /** The shareware archive and the high-resolution pack together, for the
     *  button (icculus.org's tar.gz, 2.9 MB; the pack, 1.4 MB). */
    static final String DOWNLOAD_SIZE_TEXT = "4.3 MB";

    /**
     * (Build 154; playtest, December 20: "we should at least try to get them
     * the hi res menu pack") DXX-Rebirth's high-resolution menus and fonts
     * (by zico), the same file Setup offers, from the Internet Archive's
     * copy of DXX-Rebirth's own download, checked as Setup checks it. Best
     * effort, after the shareware: without it the game plays as it would
     * without the extras. In the game's folder, where Setup puts it.
     */
    static final String HIRES = "d1xr-hires.dxa";
    static final long HIRES_SIZE = 1426884L;
    static final String HIRES_SHA256 = "b30a164fa9c6dff05eda6d50f777777df843968d32053f5cc9453fe89d5bed19";
    private static final String[] HIRES_SOURCES = {
        "https://web.archive.org/web/20230702124034id_/https://www.dxx-rebirth.com/download/dxx/res/d1xr-hires.dxa",
        "https://web.archive.org/web/20230702124034if_/https://www.dxx-rebirth.com/download/dxx/res/d1xr-hires.dxa",
    };

    private static final String[] SOURCES = {
        "https://icculus.org/d2x/data/desc14sw.tar.gz",
        "https://web.archive.org/web/2024id_/https://icculus.org/d2x/data/desc14sw.tar.gz",
        // (Build 158) The same two once more.
        "https://icculus.org/d2x/data/desc14sw.tar.gz",
        "https://web.archive.org/web/2024id_/https://icculus.org/d2x/data/desc14sw.tar.gz",
    };

    /** No archive of these files is anywhere near this big. */
    private static final long MOST_BYTES = 32L * 1024 * 1024;

    interface Progress {
        /** What is happening, in a few words, and how far (0 to 1, or -1). */
        void update(String what, float fraction);
    }

    private Shareware() {
    }

    static File folder(File dataDir) {
        return new File(dataDir, FOLDER);
    }

    /** Both files there at their sizes (checked in full when downloaded). */
    static boolean installed(File dataDir) {
        File dir = folder(dataDir);
        return new File(dir, "descent.hog").length() == HOG_SIZE
                && new File(dir, "descent.pig").length() == PIG_SIZE;
    }

    /**
     * Downloads the shareware and puts its two files in place, trying each
     * source in turn; on success both are there and checked, on failure
     * nothing is left half-done (the files go in only once both are right).
     * Throws with a short reason when no source worked. Runs on a worker
     * thread.
     */
    static String download(File dataDir, Progress progress) throws IOException {
        File dir = folder(dataDir);
        if (!dir.isDirectory() && !dir.mkdirs()) {
            throw new IOException("couldn't make the folder " + dir);
        }
        File archive = new File(dir, "download.tmp");
        File hogPart = new File(dir, "descent.hog.part");
        File pigPart = new File(dir, "descent.pig.part");
        StringBuilder failures = new StringBuilder();
        for (String source : SOURCES) {
            String host = new URL(source).getHost();
            try {
                progress.update("Downloading from " + host + "...", 0f);
                fetch(source, archive, progress, host);
                progress.update("Checking the files...", -1f);
                extract(archive, hogPart, pigPart);
                File hog = new File(dir, "descent.hog");
                File pig = new File(dir, "descent.pig");
                hog.delete();
                pig.delete();
                if (!pigPart.renameTo(pig) || !hogPart.renameTo(hog)) {
                    hog.delete();
                    pig.delete();
                    throw new IOException("couldn't put the files in place");
                }
                return host;
            } catch (IOException e) {
                failures.append(failures.length() > 0 ? "; " : "").append(host).append(": ").append(e.getMessage());
            } finally {
                archive.delete();
                hogPart.delete();
                pigPart.delete();
            }
        }
        throw new IOException(failures.toString());
    }

    /**
     * The high-resolution pack into the game's folder, unless one is there
     * already (any letter case): true if it was added now. Never throws; a
     * failure leaves nothing behind. The game's note of packs added
     * (extras-added.txt, as Setup writes it) makes the menus use it.
     */
    static boolean addHiresPack(File dataDir, Progress progress) {
        File[] all = dataDir.listFiles();
        if (all != null) {
            for (File f : all) {
                if (f.getName().equalsIgnoreCase(HIRES)) {
                    return false;
                }
            }
        }
        File part = new File(dataDir, HIRES + ".part");
        for (String source : HIRES_SOURCES) {
            try {
                String host = new URL(source).getHost();
                progress.update("Downloading the high-resolution menus...", 0f);
                fetch(source, part, progress, host);
                if (part.length() != HIRES_SIZE || !hex(sha256(part)).equals(HIRES_SHA256)) {
                    throw new IOException("not the pack Setup knows");
                }
                File pack = new File(dataDir, HIRES);
                if (!part.renameTo(pack)) {
                    throw new IOException("couldn't put it in place");
                }
                try (java.io.FileWriter note = new java.io.FileWriter(new File(dataDir, "extras-added.txt"), true)) {
                    note.write(HIRES + "\n");
                } catch (IOException e) {
                    // The menus then use it only if their setting already says so.
                }
                return true;
            } catch (IOException e) {
                android.util.Log.w("DescentQuest", "the high-resolution pack: " + e.getMessage());
            } finally {
                part.delete();
            }
        }
        return false;
    }

    private static byte[] sha256(File f) throws IOException {
        MessageDigest sha;
        try {
            sha = MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException e) {
            throw new IOException("no SHA-256 here");
        }
        try (InputStream in = new FileInputStream(f)) {
            byte[] buf = new byte[64 * 1024];
            int n;
            while ((n = in.read(buf)) > 0) {
                sha.update(buf, 0, n);
            }
        }
        return sha.digest();
    }

    private static void fetch(String source, File to, Progress progress, String host) throws IOException {
        HttpURLConnection c = (HttpURLConnection) new URL(source).openConnection();
        c.setConnectTimeout(15000);
        c.setReadTimeout(30000);
        c.setInstanceFollowRedirects(true);
        c.setRequestProperty("User-Agent", "DXX-Reality/" + BuildConfig.VERSION_NAME);
        try {
            int code = c.getResponseCode();
            if (code != HttpURLConnection.HTTP_OK) {
                throw new IOException("the server answered " + code);
            }
            if (!c.getURL().getProtocol().equals("https")) {
                throw new IOException("sent to a page without HTTPS");
            }
            long length = c.getContentLengthLong();
            if (length > MOST_BYTES) {
                throw new IOException("far too big (" + length + " bytes)");
            }
            try (InputStream in = new BufferedInputStream(c.getInputStream());
                 OutputStream out = new FileOutputStream(to)) {
                byte[] buf = new byte[64 * 1024];
                long got = 0;
                int n;
                while ((n = in.read(buf)) > 0) {
                    got += n;
                    if (got > MOST_BYTES) {
                        throw new IOException("far too big");
                    }
                    out.write(buf, 0, n);
                    progress.update(String.format(Locale.US, "Downloading from %s... %.1f MB", host, got / 1048576.0),
                            length > 0 ? (float) got / length : -1f);
                }
            }
        } finally {
            c.disconnect();
        }
    }

    /**
     * The two files from the archive (a gzipped tar or a zip, told apart by
     * their first bytes), wherever they sit in it and in any letter case,
     * each written and hashed as it is read; anything else is skipped.
     */
    private static void extract(File archive, File hogOut, File pigOut) throws IOException {
        byte[] head = new byte[2];
        try (InputStream in = new FileInputStream(archive)) {
            if (in.read(head) != 2) {
                throw new IOException("an empty download");
            }
        }
        boolean[] found = new boolean[2];
        if ((head[0] & 0xff) == 0x1f && (head[1] & 0xff) == 0x8b) {
            try (InputStream in = new GZIPInputStream(new BufferedInputStream(new FileInputStream(archive)))) {
                readTar(in, hogOut, pigOut, found);
            }
        } else if (head[0] == 'P' && head[1] == 'K') {
            try (ZipInputStream zip = new ZipInputStream(new BufferedInputStream(new FileInputStream(archive)))) {
                ZipEntry e;
                while ((e = zip.getNextEntry()) != null) {
                    if (!e.isDirectory()) {
                        take(baseName(e.getName()), zip, Long.MAX_VALUE, hogOut, pigOut, found);
                    }
                }
            }
        } else {
            throw new IOException("not an archive this knows");
        }
        if (!found[0] || !found[1]) {
            throw new IOException("the archive hasn't the shareware's descent.hog and descent.pig");
        }
    }

    private static void readTar(InputStream in, File hogOut, File pigOut, boolean[] found) throws IOException {
        byte[] header = new byte[512];
        while (readFully(in, header)) {
            if (header[0] == 0) {
                return;	// the end-of-archive blocks
            }
            String name = cString(header, 0, 100);
            String prefix = cString(header, 345, 155);
            long size = octal(header, 124, 12);
            char type = (char) header[156];
            if (!prefix.isEmpty()) {
                name = prefix + "/" + name;
            }
            long padded = (size + 511) / 512 * 512;
            if (type == '0' || type == 0) {
                long left = take(baseName(name), in, size, hogOut, pigOut, found);
                skip(in, left + (padded - size));
            } else {
                skip(in, padded);
            }
        }
    }

    /**
     * One entry of the archive: if it's one of the two files, written out
     * and checked; returns how much of the entry was left unread (0 when
     * taken).
     */
    private static long take(String name, InputStream in, long size, File hogOut, File pigOut, boolean[] found) throws IOException {
        String lower = name.toLowerCase(Locale.US);
        int which = lower.equals("descent.hog") ? 0 : lower.equals("descent.pig") ? 1 : -1;
        if (which < 0) {
            return size == Long.MAX_VALUE ? 0 : size;
        }
        long expected = which == 0 ? HOG_SIZE : PIG_SIZE;
        if (size != Long.MAX_VALUE && size != expected) {
            throw new IOException(name + " isn't the shareware v1.4's (" + size + " bytes)");
        }
        MessageDigest sha;
        try {
            sha = MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException e) {
            throw new IOException("no SHA-256 here");
        }
        long got = 0;
        try (OutputStream out = new FileOutputStream(which == 0 ? hogOut : pigOut)) {
            byte[] buf = new byte[64 * 1024];
            while (got < expected) {
                int n = in.read(buf, 0, (int) Math.min(buf.length, expected - got));
                if (n <= 0) {
                    break;
                }
                sha.update(buf, 0, n);
                out.write(buf, 0, n);
                got += n;
            }
        }
        if (got != expected || (size == Long.MAX_VALUE && in.read() != -1)) {
            throw new IOException(name + " isn't the shareware v1.4's (its size)");
        }
        if (!hex(sha.digest()).equals(which == 0 ? HOG_SHA256 : PIG_SHA256)) {
            throw new IOException(name + " isn't the shareware v1.4's (its contents)");
        }
        found[which] = true;
        return size == Long.MAX_VALUE ? 0 : size - got;
    }

    private static String baseName(String path) {
        int slash = Math.max(path.lastIndexOf('/'), path.lastIndexOf('\\'));
        return slash >= 0 ? path.substring(slash + 1) : path;
    }

    private static boolean readFully(InputStream in, byte[] b) throws IOException {
        int got = 0;
        while (got < b.length) {
            int n = in.read(b, got, b.length - got);
            if (n < 0) {
                if (got == 0) {
                    return false;
                }
                throw new IOException("the archive ends early");
            }
            got += n;
        }
        return true;
    }

    private static void skip(InputStream in, long n) throws IOException {
        byte[] buf = new byte[8192];
        while (n > 0) {
            int r = in.read(buf, 0, (int) Math.min(buf.length, n));
            if (r < 0) {
                throw new IOException("the archive ends early");
            }
            n -= r;
        }
    }

    private static String cString(byte[] b, int off, int len) {
        int end = off;
        while (end < off + len && b[end] != 0) {
            end++;
        }
        return new String(b, off, end - off, java.nio.charset.StandardCharsets.ISO_8859_1).trim();
    }

    private static long octal(byte[] b, int off, int len) throws IOException {
        long v = 0;
        boolean any = false;
        for (int i = off; i < off + len; i++) {
            int c = b[i] & 0xff;
            if (c >= '0' && c <= '7') {
                v = v * 8 + (c - '0');
                any = true;
                if (v > MOST_BYTES) {
                    throw new IOException("an entry far too big");
                }
            } else if (any || (c != ' ' && c != 0)) {
                break;
            }
        }
        return v;
    }

    private static String hex(byte[] b) {
        StringBuilder s = new StringBuilder(b.length * 2);
        for (byte x : b) {
            s.append(String.format(Locale.US, "%02x", x & 0xff));
        }
        return s.toString();
    }
}
