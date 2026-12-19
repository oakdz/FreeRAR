// FreeRAR Android — no-UI "Open with" extractor.
// Receives ACTION_VIEW / ACTION_SEND content URIs from file managers, extracts
// the archive natively (libarchive via JNI) into a cache dir, publishes the
// files to public Downloads/FreeRAR/<archive-name>/ via MediaStore, and shows
// only a toast (plus a password dialog when the archive is encrypted).
// SPDX-License-Identifier: GPL-3.0-or-later
package org.freerar.android;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ContentResolver;
import android.content.ComponentName;
import android.content.ContentValues;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.DocumentsContract;
import android.provider.MediaStore;
import android.provider.OpenableColumns;
import android.text.InputType;
import android.webkit.MimeTypeMap;
import android.widget.EditText;
import android.widget.Toast;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.atomic.AtomicReference;

public class MainActivity extends Activity {
    static {
        System.loadLibrary("freerar_android");
    }

    // Returns null on success, "PASSWORD_REQUIRED", "WRONG_PASSWORD" or an error.
    private static native String nativeExtract(String archivePath, String destDir, String password);

    private final Handler mainHandler = new Handler(Looper.getMainLooper());

    private void toast(final String message) {
        mainHandler.post(() -> Toast.makeText(getApplicationContext(), message, Toast.LENGTH_LONG).show());
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        final Intent intent = getIntent();
        final Uri uri = archiveUri(intent);
        if (uri == null) {
            toast("FreeRAR: no archive to extract");
            finish();
            return;
        }
        new Thread(() -> handleUri(uri), "freerar-extract").start();
    }

    @SuppressWarnings("deprecation")
    private static Uri archiveUri(Intent intent) {
        if (intent == null) return null;
        Uri uri = intent.getData();
        if (uri == null) {
            Object extra = intent.getParcelableExtra(Intent.EXTRA_STREAM);
            if (extra instanceof Uri) uri = (Uri) extra;
        }
        if (uri == null && intent.getClipData() != null && intent.getClipData().getItemCount() > 0) {
            uri = intent.getClipData().getItemAt(0).getUri();
        }
        return uri;
    }

    private String displayName(Uri uri, String fallback) {
        String name = null;
        if (ContentResolver.SCHEME_CONTENT.equals(uri.getScheme())) {
            try (Cursor cursor = getContentResolver().query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
                if (cursor != null && cursor.moveToFirst()) {
                    int idx = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                    if (idx >= 0) name = cursor.getString(idx);
                }
            } catch (Exception ignored) {
            }
        }
        if (name == null || name.isEmpty()) {
            String path = uri.getPath();
            if (path != null) {
                int slash = path.lastIndexOf('/');
                name = slash >= 0 ? path.substring(slash + 1) : path;
            }
        }
        if (name == null || name.isEmpty()) name = fallback;
        // Keep it a simple file name (no path separators or control chars).
        name = name.replaceAll("[\\\\/:*?\"<>|\\x00-\\x1f]", "_");
        if (name.equals(".") || name.equals("..")) name = fallback;
        return name;
    }

    private void copyUriToFile(Uri uri, File out) throws Exception {
        File parent = out.getParentFile();
        if (parent != null) parent.mkdirs();
        try (InputStream in = openStream(uri); OutputStream os = new FileOutputStream(out)) {
            if (in == null) throw new IllegalStateException("cannot open input file");
            byte[] buf = new byte[65536];
            int n;
            while ((n = in.read(buf)) > 0) os.write(buf, 0, n);
        }
    }

    private InputStream openStream(Uri uri) throws Exception {
        if ("file".equals(uri.getScheme())) {
            String path = uri.getPath();
            if (path == null) throw new IllegalStateException("invalid file URI");
            return new FileInputStream(new File(path));
        }
        return getContentResolver().openInputStream(uri);
    }

    private void handleUri(Uri uri) {
        try {
            String name = displayName(uri, "archive");
            toast("FreeRAR: extracting " + name + " ...");

            File workRoot = new File(getCacheDir(), "work");
            deleteRecursive(workRoot);
            File inDir = new File(workRoot, "in");
            File outDir = new File(workRoot, "out");
            if (!inDir.mkdirs() || !outDir.mkdirs()) {
                toast("FreeRAR: cannot prepare storage");
                finish();
                return;
            }
            File inFile = new File(inDir, name);
            copyUriToFile(uri, inFile);

            String result = nativeExtract(inFile.getAbsolutePath(), outDir.getAbsolutePath(), null);
            while ("PASSWORD_REQUIRED".equals(result) || "WRONG_PASSWORD".equals(result)) {
                String message = "WRONG_PASSWORD".equals(result)
                        ? "Wrong password, try again" : "Archive password";
                String password = promptPassword(message);
                if (password == null) {
                    toast("FreeRAR: cancelled");
                    deleteRecursive(workRoot);
                    finish();
                    return;
                }
                result = nativeExtract(inFile.getAbsolutePath(), outDir.getAbsolutePath(), password);
            }
            if (result != null) {
                toast("FreeRAR: " + result);
                deleteRecursive(workRoot);
                finish();
                return;
            }

            String baseName = stripExtension(name);
            int count = publishToDownloads(outDir, baseName);
            deleteRecursive(workRoot);
            if (count <= 0) {
                toast("FreeRAR: archive is empty");
                finish();
                return;
            }
            showSuccessDialog(count, baseName);
            return;
        } catch (Exception e) {
            String msg = e.getMessage();
            toast("FreeRAR: " + (msg == null || msg.isEmpty() ? "extraction failed" : msg));
        }
        finish();
    }

    // Success dialog: "File extracted successfully" with an Open button that
    // opens the extraction folder in the system file manager / DocumentsUI.
    private void showSuccessDialog(int count, String baseName) {
        mainHandler.post(() -> {
            String message = "File extracted successfully\n\n"
                    + count + " file" + (count == 1 ? "" : "s")
                    + " in Download/FreeRAR/" + baseName;
            new AlertDialog.Builder(this)
                    .setTitle("FreeRAR")
                    .setMessage(message)
                    .setCancelable(false)
                    .setPositiveButton("Open", (d, w) -> {
                        openExtractedFolder(baseName);
                        finish();
                    })
                    .setNegativeButton("Close", (d, w) -> finish())
                    .show();
        });
    }

    private void openExtractedFolder(String baseName) {
        String docId = "primary:Download/FreeRAR/" + baseName;
        Uri docUri = DocumentsContract.buildDocumentUri("com.android.externalstorage.documents", docId);
        try {
            Intent view = new Intent(Intent.ACTION_VIEW);
            view.setDataAndType(docUri, DocumentsContract.Document.MIME_TYPE_DIR);
            view.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
            startActivity(view);
            return;
        } catch (Exception ignored) {
        }
        // Explicit DocumentsUI entry points (Google Files / AOSP Files).
        for (String pkg : new String[]{"com.google.android.documentsui", "com.android.documentsui"}) {
            try {
                Intent view = new Intent(Intent.ACTION_VIEW);
                view.setDataAndType(docUri, DocumentsContract.Document.MIME_TYPE_DIR);
                view.setComponent(new ComponentName(pkg, "com.android.documentsui.files.FilesActivity"));
                view.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
                startActivity(view);
                return;
            } catch (Exception ignored) {
            }
        }
        // Third-party file managers (MiXplorer, Amaze, FX, ...).
        try {
            Intent view = new Intent(Intent.ACTION_VIEW);
            view.setDataAndType(docUri, "resource/folder");
            view.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
            startActivity(view);
            return;
        } catch (Exception ignored) {
        }
        // Last resort: the system Downloads screen.
        try {
            Intent dl = new Intent("android.intent.action.VIEW_DOWNLOADS");
            dl.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            startActivity(dl);
            return;
        } catch (Exception ignored) {
        }
        toast("FreeRAR: extracted to Download/FreeRAR/" + baseName);
    }

    private String promptPassword(String title) {
        final AtomicReference<String> value = new AtomicReference<>(null);
        final CountDownLatch latch = new CountDownLatch(1);
        mainHandler.post(() -> {
            try {
                EditText input = new EditText(this);
                input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
                input.setHint("Password");
                AlertDialog dialog = new AlertDialog.Builder(this)
                        .setTitle(title)
                        .setView(input)
                        .setCancelable(false)
                        .setPositiveButton("Extract", (d, w) -> {
                            value.set(input.getText().toString());
                            latch.countDown();
                        })
                        .setNegativeButton("Cancel", (d, w) -> {
                            value.set(null);
                            latch.countDown();
                        })
                        .create();
                dialog.show();
            } catch (Exception e) {
                latch.countDown();
            }
        });
        try {
            latch.await();
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return null;
        }
        return value.get();
    }

    private static String stripExtension(String name) {
        int dot = name.lastIndexOf('.');
        if (dot > 0) name = name.substring(0, dot);
        name = name.replaceAll("[\\\\/:*?\"<>|]", "_");
        if (name.isEmpty()) name = "extracted";
        return name;
    }

    private String guessMime(String fileName) {
        int dot = fileName.lastIndexOf('.');
        if (dot >= 0 && dot + 1 < fileName.length()) {
            String mime = MimeTypeMap.getSingleton().getMimeTypeFromExtension(fileName.substring(dot + 1).toLowerCase());
            if (mime != null) return mime;
        }
        return "application/octet-stream";
    }

    private int publishToDownloads(File outDir, String baseName) throws Exception {
        return publishDir(outDir, outDir, baseName);
    }

    private int publishDir(File root, File dir, String baseName) throws Exception {
        File[] children = dir.listFiles();
        if (children == null) return 0;
        int count = 0;
        ContentResolver cr = getContentResolver();
        for (File child : children) {
            if (child.isDirectory()) {
                count += publishDir(root, child, baseName);
                continue;
            }
            String rel = root.toPath().relativize(child.toPath()).toString().replace(File.separatorChar, '/');
            int slash = rel.lastIndexOf('/');
            String sub = slash > 0 ? rel.substring(0, slash) : "";
            String relativePath = android.os.Environment.DIRECTORY_DOWNLOADS + "/FreeRAR/" + baseName + "/"
                    + (sub.isEmpty() ? "" : sub + "/");
            ContentValues values = new ContentValues();
            values.put(MediaStore.Downloads.DISPLAY_NAME, child.getName());
            values.put(MediaStore.Downloads.MIME_TYPE, guessMime(child.getName()));
            values.put(MediaStore.Downloads.RELATIVE_PATH, relativePath);
            values.put(MediaStore.Downloads.IS_PENDING, 1);
            Uri item = cr.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, values);
            if (item == null) continue;
            try (InputStream in = new FileInputStream(child); OutputStream out = cr.openOutputStream(item)) {
                if (out == null) throw new IllegalStateException("cannot write to Downloads");
                byte[] buf = new byte[65536];
                int n;
                while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            }
            values.clear();
            values.put(MediaStore.Downloads.IS_PENDING, 0);
            cr.update(item, values, null, null);
            count++;
        }
        return count;
    }

    private static void deleteRecursive(File f) {
        if (f == null || !f.exists()) return;
        File[] kids = f.listFiles();
        if (kids != null) {
            for (File k : kids) deleteRecursive(k);
        }
        f.delete();
    }
}
