package com.lowpoly.mesh;

import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.provider.OpenableColumns;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayDeque;
import org.libsdl.app.SDLActivity;

public class MainActivity extends SDLActivity {
    private static final int RC_SAVE = 7301;
    private static final int RC_OPEN = 7302;
    private static final long MAX_OPEN_BYTES = 64L * 1024L * 1024L;

    private static final class Req { String name, mime, path; }

    private final ArrayDeque<Req> queue = new ArrayDeque<>();
    private Req current;

    public static native void nativeSaveResult(boolean ok, String name);
    public static native void nativeOpenResult(String path);

    /* called from native (export.c, project_io.c) */
    public void requestSave(String name, String mime, String path) {
        final Req r = new Req();
        r.name = name; r.mime = mime; r.path = path;
        runOnUiThread(new Runnable() {
            @Override public void run() { queue.add(r); pump(); }
        });
    }

    /* called from native (project_io.c): pick a .map file, copy it to app storage, report the path */
    public void requestOpen() {
        runOnUiThread(new Runnable() {
            @Override public void run() {
                Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                i.addCategory(Intent.CATEGORY_OPENABLE);
                i.setType("*/*");
                try {
                    startActivityForResult(i, RC_OPEN);
                } catch (Exception e) {
                    nativeOpenResult(null);
                }
            }
        });
    }

    private void pump() {
        if (current != null) return;
        current = queue.poll();
        if (current == null) return;
        Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType(current.mime);
        i.putExtra(Intent.EXTRA_TITLE, current.name);
        try {
            startActivityForResult(i, RC_SAVE);
        } catch (Exception e) {
            finishCurrent(false, current.name);
        }
    }

    private void finishCurrent(boolean ok, String shown) {
        Req r = current;
        current = null;
        if (r != null) new File(r.path).delete();
        nativeSaveResult(ok, shown);
        pump();
    }

    /* Some pickers append ".bin" to octet-stream files; rename back to the wanted name. */
    private String fixName(Uri u, String want) {
        String shown = want;
        try (Cursor c = getContentResolver().query(u, new String[] { OpenableColumns.DISPLAY_NAME }, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                String got = c.getString(0);
                if (got != null) {
                    shown = got;
                    if (got.equals(want + ".bin")) {
                        Uri r = DocumentsContract.renameDocument(getContentResolver(), u, want);
                        if (r != null) shown = want;
                    }
                }
            }
        } catch (Exception e) {
            /* keep the name as reported */
        }
        return shown;
    }

    private void handleOpen(int res, Intent data) {
        if (res != RESULT_OK || data == null || data.getData() == null) {
            nativeOpenResult(null);
            return;
        }
        File out = new File(getFilesDir(), "open.tmp");
        boolean ok = false;
        try (InputStream in = getContentResolver().openInputStream(data.getData());
             OutputStream os = new FileOutputStream(out, false)) {
            if (in != null) {
                byte[] buf = new byte[65536];
                long total = 0;
                int n;
                ok = true;
                while ((n = in.read(buf)) > 0) {
                    total += n;
                    if (total > MAX_OPEN_BYTES) { ok = false; break; }
                    os.write(buf, 0, n);
                }
                os.flush();
            }
        } catch (Exception e) {
            ok = false;
        }
        if (!ok) out.delete();
        nativeOpenResult(ok ? out.getAbsolutePath() : null);
    }

    @Override
    public void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (req == RC_OPEN) {
            handleOpen(res, data);
            return;
        }
        if (req != RC_SAVE || current == null) return;
        boolean ok = false;
        String shown = current.name;
        if (res == RESULT_OK && data != null && data.getData() != null) {
            Uri u = data.getData();
            try (InputStream in = new FileInputStream(current.path);
                 OutputStream out = getContentResolver().openOutputStream(u, "wt")) {
                byte[] buf = new byte[65536];
                int n;
                while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                out.flush();
                ok = true;
            } catch (Exception e) {
                ok = false;
            }
            if (ok) shown = fixName(u, current.name);
        }
        finishCurrent(ok, shown);
    }
}
