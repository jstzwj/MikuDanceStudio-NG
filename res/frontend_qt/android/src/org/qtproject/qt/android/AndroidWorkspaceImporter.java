package org.qtproject.qt.android;

import android.app.Activity;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;

/**
 * W372 (CTO): Android SAF directory-tree import into the app-private workspace.
 * The system picker returns a tree URI; this helper copies the whole tree with
 * DocumentsContract/ContentResolver into the temporary directory prepared by
 * C++. C++ commits the directory only after this returns success and removes it
 * on any failure. No storage permission is requested; the SAF read grant is
 * used only while copying.
 */
public final class AndroidWorkspaceImporter {
    private static final int REQUEST_TREE = 0x4D53; // "MS"
    private static final int MAX_DEPTH = 32;
    private static final long MAX_ENTRIES = 20000;
    private static native void nativeTreePicked(String uri);

    /** Starts the system SAF directory picker; the result comes back through
     *  EditorActivity.onActivityResult -> handleActivityResult. */
    public static void pickTree(Activity activity) {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
        activity.startActivityForResult(intent, REQUEST_TREE);
    }

    /** Returns true when this result belongs to our picker. */
    public static boolean handleActivityResult(int requestCode, int resultCode, Intent data) {
        if (requestCode != REQUEST_TREE)
            return false;
        String uri = "";
        if (resultCode == Activity.RESULT_OK && data != null && data.getData() != null)
            uri = data.getData().toString();
        nativeTreePicked(uri);
        return true;
    }

    /**
     * Copies the selected tree into destinationTmp, preserving relative paths.
     * Returns "" on success, otherwise a stable error code:
     * invalid-arguments / not-a-tree / permission-denied / provider-unavailable /
     * read-failed / destination-unwritable / limit-exceeded / depth-exceeded /
     * entry-limit-exceeded / unsafe-name.
     */
    public static String importTree(Context context, String treeUri, String destinationTmp,
                                    long maxBytes) {
        if (context == null || treeUri == null || treeUri.isEmpty() || destinationTmp == null
                || maxBytes <= 0)
            return "invalid-arguments";
        final Uri tree;
        try {
            tree = Uri.parse(treeUri);
            if (!DocumentsContract.isTreeUri(tree))
                return "not-a-tree";
        } catch (Exception e) {
            return "not-a-tree";
        }
        final File root = new File(destinationTmp);
        if (!root.isDirectory() && !root.mkdirs())
            return "destination-unwritable";
        final ContentResolver resolver = context.getContentResolver();
        final long[] budget = {maxBytes, 0};
        try {
            final String rootId = DocumentsContract.getTreeDocumentId(tree);
            copyChildren(resolver, tree, rootId, root, 0, budget);
            return "";
        } catch (LimitException e) {
            return e.code;
        } catch (SecurityException e) {
            return "permission-denied";
        } catch (Exception e) {
            return "read-failed";
        }
    }

    private static final class LimitException extends Exception {
        final String code;

        LimitException(String code) {
            this.code = code;
        }
    }

    private static void copyChildren(ContentResolver resolver, Uri tree, String parentId, File dir,
                                     int depth, long[] budget) throws Exception {
        if (depth > MAX_DEPTH)
            throw new LimitException("depth-exceeded");
        final Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, parentId);
        final String[] projection = {
            DocumentsContract.Document.COLUMN_DOCUMENT_ID,
            DocumentsContract.Document.COLUMN_DISPLAY_NAME,
            DocumentsContract.Document.COLUMN_MIME_TYPE,
            DocumentsContract.Document.COLUMN_SIZE
        };
        try (Cursor cursor = resolver.query(children, projection, null, null, null)) {
            if (cursor == null)
                throw new LimitException("provider-unavailable");
            while (cursor.moveToNext()) {
                if (++budget[1] > MAX_ENTRIES)
                    throw new LimitException("entry-limit-exceeded");
                final String id = cursor.getString(0);
                final String name = cursor.getString(1);
                final String mime = cursor.getString(2);
                final long size = cursor.isNull(3) ? -1 : cursor.getLong(3);
                if (id == null || name == null || name.isEmpty())
                    throw new LimitException("read-failed");
                // Hidden provider artifacts are skipped; any path separator or
                // parent reference is rejected (path traversal / symlink-like).
                if (name.startsWith("."))
                    continue;
                if (name.equals("..") || name.indexOf('/') >= 0 || name.indexOf('\\') >= 0
                        || name.indexOf('\0') >= 0)
                    throw new LimitException("unsafe-name");
                final File target = new File(dir, name);
                if (DocumentsContract.Document.MIME_TYPE_DIR.equals(mime)) {
                    if (!target.isDirectory() && !target.mkdirs())
                        throw new LimitException("destination-unwritable");
                    copyChildren(resolver, tree, id, target, depth + 1, budget);
                } else {
                    if (size > budget[0])
                        throw new LimitException("limit-exceeded");
                    final Uri document = DocumentsContract.buildDocumentUriUsingTree(tree, id);
                    try (InputStream in = resolver.openInputStream(document);
                         OutputStream out = new FileOutputStream(target)) {
                        if (in == null)
                            throw new LimitException("read-failed");
                        final byte[] buffer = new byte[256 * 1024];
                        int read;
                        while ((read = in.read(buffer)) > 0) {
                            budget[0] -= read;
                            if (budget[0] < 0)
                                throw new LimitException("limit-exceeded");
                            out.write(buffer, 0, read);
                        }
                    }
                }
            }
        }
    }

    private AndroidWorkspaceImporter() {}
}
