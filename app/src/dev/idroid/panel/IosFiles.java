// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.content.res.AssetFileDescriptor;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.graphics.Point;
import android.net.Uri;
import android.os.CancellationSignal;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import android.provider.DocumentsContract.Root;
import android.provider.DocumentsProvider;
import android.util.Log;
import android.webkit.MimeTypeMap;

import java.io.File;
import java.io.FileNotFoundException;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Locale;

public final class IosFiles extends DocumentsProvider {
    private static final String TAG = "iDroid";
    static final String AUTHORITY = "dev.xlipse.panel.files";

    private static final String FILES = "files", MOBILE = "mobile";
    private static final String DOWNLOADS = "downloads";
    static final String MAC_DOWNLOADS = rootId(Device.MAC, DOWNLOADS);
    private static final Device[] IOS_DEVICES = iosDevices();

    private static Device[] iosDevices() {
        ArrayList<Device> out = new ArrayList<>();
        for (Device d : Device.listed()) if (d.ios()) out.add(d);
        return out.toArray(new Device[0]);
    }

    private static final String[] ROOT_COLUMNS = {
            Root.COLUMN_ROOT_ID, Root.COLUMN_FLAGS, Root.COLUMN_ICON, Root.COLUMN_TITLE,
            Root.COLUMN_SUMMARY, Root.COLUMN_DOCUMENT_ID, Root.COLUMN_AVAILABLE_BYTES, Root.COLUMN_MIME_TYPES,
    };
    private static final String[] DOCUMENT_COLUMNS = {
            Document.COLUMN_DOCUMENT_ID, Document.COLUMN_MIME_TYPE, Document.COLUMN_DISPLAY_NAME,
            Document.COLUMN_LAST_MODIFIED, Document.COLUMN_FLAGS, Document.COLUMN_SIZE,
    };

    @Override
    public boolean onCreate() {
        return true;
    }

    static File mobile(Context c, Device d) {
        return new File(d.home(c), "root/private/var/mobile");
    }

    static File localStorage(Context c) {
        return localStorage(c, Device.current(c));
    }

    static File localStorage(Context c, Device d) {
        return d == null || !d.ios() ? null : IosFileTree.localStorage(mobile(c, d));
    }

    private static String rootId(Device d, String kind) {
        return d.name().toLowerCase(Locale.ROOT) + "." + kind;
    }

    private Device iosDevice(String root) {
        int dot = root.indexOf('.');
        if (dot < 0) return null;
        for (Device d : Device.values())
            if (d.ios() && d.name().toLowerCase(Locale.ROOT).equals(root.substring(0, dot)))
                return d.installed(getContext()) ? d : null;
        return null;
    }

    static File macDownloads(Context c) {
        if (!Device.MAC.installed(c)) return null;
        return IosFileTree.macDownloads(c.getFilesDir(), Device.MAC.home(c));
    }

    private File base(String root) {
        if (MAC_DOWNLOADS.equals(root)) return macDownloads(getContext());
        Device d = iosDevice(root);
        if (d == null) return null;
        String kind = root.substring(root.indexOf('.') + 1);
        if (FILES.equals(kind)) return localStorage(getContext(), d);
        if (MOBILE.equals(kind)) return mobile(getContext(), d);
        return null;
    }

    private File file(String id) throws FileNotFoundException {
        return file(id, false);
    }

    private File file(String id, boolean forDeletion) throws FileNotFoundException {
        int colon = id.indexOf(':');
        File base = colon < 0 ? null : base(id.substring(0, colon));
        if (base == null) throw new FileNotFoundException("no root for " + id);
        String rel = id.substring(colon + 1);
        return forDeletion ? IosFileTree.forDeletion(base, rel, id) : IosFileTree.inside(base, rel, id);
    }

    static void rootsChanged(Context c) {
        c.getContentResolver().notifyChange(DocumentsContract.buildRootsUri(AUTHORITY), null, false);
    }

    static String rootsState(Context c) {
        return rootsState(c, null, null);
    }

    static String rootsState(Context c, Device resolvedDevice, File resolvedStorage) {
        StringBuilder b = new StringBuilder();
        for (Device d : IOS_DEVICES) {
            if (!d.installed(c)) continue;
            File storage = d == resolvedDevice ? resolvedStorage : localStorage(c, d);
            b.append(d.name()).append(storage != null ? "+" : "-");
        }
        if (macDownloads(c) != null) b.append(Device.MAC.name());
        return b.toString();
    }

    private String id(String parentId, String name) {
        int colon = parentId.indexOf(':');
        String rel = parentId.substring(colon + 1);
        return parentId.substring(0, colon + 1) + (rel.isEmpty() ? name : rel + "/" + name);
    }

    private static String root(String id) {
        return id.substring(0, Math.max(0, id.indexOf(':')));
    }

    private static String parent(String id) {
        int colon = id.indexOf(':'), slash = id.lastIndexOf('/');
        return slash > colon ? id.substring(0, slash) : id.substring(0, colon + 1);
    }

    @Override
    public Cursor queryRoots(String[] projection) {
        MatrixCursor c = new MatrixCursor(projection != null ? projection : ROOT_COLUMNS);
        Context ctx = getContext();
        for (Device d : IOS_DEVICES) {
            if (!d.installed(ctx)) continue;
            File files = localStorage(ctx, d);
            if (files != null) addRoot(c, d, FILES, R.string.files_root_files, R.string.files_root_files_summary, files);
            addRoot(c, d, MOBILE, R.string.files_root_mobile, R.string.files_root_mobile_summary, mobile(ctx, d));
        }
        File downloads = macDownloads(ctx);
        if (downloads != null) addRoot(c, Device.MAC, DOWNLOADS, R.string.files_mac_downloads,
                R.string.files_mac_downloads_summary, downloads);
        c.setNotificationUri(ctx.getContentResolver(), DocumentsContract.buildRootsUri(AUTHORITY));
        return c;
    }

    private static String title(Device d, String text) {
        String name = d.words(text).toString();
        return d.latest() ? name : name + " (" + d.system + " " + d.version + ")";
    }

    private void addRoot(MatrixCursor c, Device d, String kind, int title, int summary, File dir) {
        if (!dir.isDirectory()) return;
        String id = rootId(d, kind);
        Context text = AppLanguage.wrap(getContext());
        MatrixCursor.RowBuilder row = c.newRow();
        row.add(Root.COLUMN_ROOT_ID, id);
        row.add(Root.COLUMN_DOCUMENT_ID, id + ":");
        row.add(Root.COLUMN_TITLE, title(d, text.getString(title)));
        row.add(Root.COLUMN_SUMMARY, d.words(text.getString(summary)).toString());
        row.add(Root.COLUMN_FLAGS, Root.FLAG_SUPPORTS_CREATE | Root.FLAG_LOCAL_ONLY | Root.FLAG_SUPPORTS_IS_CHILD);
        row.add(Root.COLUMN_ICON, R.mipmap.ic_launcher);
        row.add(Root.COLUMN_AVAILABLE_BYTES, dir.getUsableSpace());
        row.add(Root.COLUMN_MIME_TYPES, "*/*");
    }

    @Override
    public Cursor queryDocument(String id, String[] projection) throws FileNotFoundException {
        MatrixCursor c = new MatrixCursor(projection != null ? projection : DOCUMENT_COLUMNS);
        File f = file(id);
        if (!f.exists()) throw new FileNotFoundException(id);
        addDocument(c, id, f);
        return c;
    }

    @Override
    public Cursor queryChildDocuments(String parentId, String[] projection, String sortOrder)
            throws FileNotFoundException {
        MatrixCursor c = new MatrixCursor(projection != null ? projection : DOCUMENT_COLUMNS);
        int colon = parentId.indexOf(':');
        File base = colon < 0 ? null : base(parentId.substring(0, colon));
        if (base == null) throw new FileNotFoundException("no root for " + parentId);
        for (File f : IosFileTree.listChildren(base, parentId.substring(colon + 1), parentId)) {
            addDocument(c, id(parentId, f.getName()), f);
        }
        c.setNotificationUri(getContext().getContentResolver(),
                DocumentsContract.buildChildDocumentsUri(AUTHORITY, parentId));
        return c;
    }

    private void addDocument(MatrixCursor c, String id, File f) {
        int flags = 0;
        boolean top = IosFileTree.isRootId(id);
        boolean directory = f.isDirectory();
        if (directory) {
            if (f.canWrite()) flags |= Document.FLAG_DIR_SUPPORTS_CREATE;
        } else if (f.canWrite()) {
            flags |= Document.FLAG_SUPPORTS_WRITE;
        }
        String type = mime(f, directory);
        if (type.startsWith("image/")) flags |= Document.FLAG_SUPPORTS_THUMBNAIL;
        File parent = top ? null : f.getParentFile();
        if (parent != null && parent.canWrite())
            flags |= Document.FLAG_SUPPORTS_DELETE | Document.FLAG_SUPPORTS_RENAME;
        MatrixCursor.RowBuilder row = c.newRow();
        row.add(Document.COLUMN_DOCUMENT_ID, id);
        String name = f.getName();
        if (top) {
            String root = root(id);
            Context text = AppLanguage.wrap(getContext());
            if (MAC_DOWNLOADS.equals(root)) {
                name = text.getString(R.string.files_mac_downloads);
            } else {
                Device d = iosDevice(root);
                name = title(d != null ? d : Device.PHONE, text.getString(
                        root.endsWith("." + FILES) ? R.string.files_root_files : R.string.files_root_mobile));
            }
        }
        row.add(Document.COLUMN_DISPLAY_NAME, name);
        row.add(Document.COLUMN_MIME_TYPE, type);
        row.add(Document.COLUMN_SIZE, directory ? null : f.length());
        row.add(Document.COLUMN_LAST_MODIFIED, f.lastModified());
        row.add(Document.COLUMN_FLAGS, flags);
    }

    private static String mime(File f, boolean directory) {
        if (directory) return Document.MIME_TYPE_DIR;
        String name = f.getName();
        int dot = name.lastIndexOf('.');
        if (dot > 0) {
            String m = MimeTypeMap.getSingleton().getMimeTypeFromExtension(name.substring(dot + 1).toLowerCase(Locale.ROOT));
            if (m != null) return m;
        }
        return "application/octet-stream";
    }

    @Override
    public String getDocumentType(String id) throws FileNotFoundException {
        File f = file(id);
        return mime(f, f.isDirectory());
    }

    @Override
    public DocumentsContract.Path findDocumentPath(String parentId, String id) throws FileNotFoundException {
        if (!file(id).exists()) throw new FileNotFoundException(id);
        if (parentId != null && !parentId.equals(id) && !isChildDocument(parentId, id))
            throw new FileNotFoundException(id);
        String rootId = root(id);
        String top = parentId == null ? rootId + ":" : parentId;
        ArrayList<String> path = new ArrayList<>();
        for (String part = id; ; part = parent(part)) {
            path.add(part);
            if (part.equals(top)) break;
            if (part.equals(rootId + ":")) throw new FileNotFoundException(id);
        }
        java.util.Collections.reverse(path);
        return new DocumentsContract.Path(parentId == null ? rootId : null, path);
    }

    @Override
    public boolean isChildDocument(String parentId, String id) {
        if (!root(parentId).equals(root(id))) return false;
        try {
            String p = file(parentId).getCanonicalPath(), c = file(id).getCanonicalPath();
            return c.startsWith(p + File.separator);
        } catch (IOException e) {
            return false;
        }
    }

    @Override
    public ParcelFileDescriptor openDocument(String id, String mode, CancellationSignal signal)
            throws FileNotFoundException {
        File f = file(id);
        if (f.isDirectory()) throw new FileNotFoundException(id + " is a folder");
        int access = ParcelFileDescriptor.parseMode(mode);
        boolean mac = MAC_DOWNLOADS.equals(root(id));
        if (mac) {
            if (!f.isFile()) throw new FileNotFoundException(id);
            access &= ~ParcelFileDescriptor.MODE_CREATE;
        }
        if ((access & ParcelFileDescriptor.MODE_WRITE_ONLY) == 0)
            return ParcelFileDescriptor.open(f, access);
        String key = mac ? null : identity(f);
        WRITES.opened(key);
        try {
            return ParcelFileDescriptor.open(f, access, new android.os.Handler(android.os.Looper.getMainLooper()),
                    e -> {
                        WRITES.closed(key);
                        if (!mac) shared(f);
                        changed(parent(id));
                    });
        } catch (IOException e) {
            WRITES.failed(key);
            throw new FileNotFoundException(id + ": " + e.getMessage());
        }
    }

    private static final FileWrites WRITES = new FileWrites();

    private static String identity(File f) {
        try {
            android.system.StructStat st = android.system.Os.stat(f.getPath());
            return st.st_dev + ":" + st.st_ino;
        } catch (android.system.ErrnoException e) {
            return null;
        }
    }

    static boolean writing(File f) {
        return WRITES.writing(identity(f));
    }

    static boolean placeholder(File f) {
        return WRITES.placeholder(identity(f));
    }

    @Override
    public AssetFileDescriptor openDocumentThumbnail(String id, Point size, CancellationSignal signal)
            throws FileNotFoundException {
        ParcelFileDescriptor pfd = ParcelFileDescriptor.open(file(id), ParcelFileDescriptor.MODE_READ_ONLY);
        return new AssetFileDescriptor(pfd, 0, AssetFileDescriptor.UNKNOWN_LENGTH);
    }

    @Override
    public String createDocument(String parentId, String mimeType, String displayName) throws FileNotFoundException {
        File dir = file(parentId);
        String name = displayName.replace('/', '_');
        if (name.isEmpty() || name.equals(".") || name.equals("..")) name = "_";
        File f = new File(dir, name);
        for (int n = 2; f.exists(); n++) {
            int dot = name.lastIndexOf('.');
            String stem = dot > 0 ? name.substring(0, dot) : name, ext = dot > 0 ? name.substring(dot) : "";
            f = new File(dir, stem + " (" + n + ")" + ext);
        }
        String id = id(parentId, f.getName());
        file(id);
        boolean mac = MAC_DOWNLOADS.equals(root(id));
        try {
            boolean made = Document.MIME_TYPE_DIR.equals(mimeType) ? f.mkdir() : f.createNewFile();
            if (!made) throw new IOException("not made");
            String key = !mac && f.isFile() ? identity(f) : null;
            WRITES.made(key);
        } catch (IOException e) {
            throw new FileNotFoundException("cannot make " + id + ": " + e.getMessage());
        }
        if (!mac) shared(f);
        changed(parentId);
        return id;
    }

    @Override
    public String renameDocument(String id, String displayName) throws FileNotFoundException {
        if (IosFileTree.isRootId(id)) throw new FileNotFoundException("a root is not renamed");
        File f = file(id);
        String name = displayName.replace('/', '_');
        String parentId = parent(id), to = id(parentId, name);
        File t = file(to);
        if (t.exists() || !f.renameTo(t)) throw new FileNotFoundException("cannot rename " + id + " to " + name);
        changed(parentId);
        return to;
    }

    @Override
    public void deleteDocument(String id) throws FileNotFoundException {
        if (IosFileTree.isRootId(id)) throw new FileNotFoundException("a root is not deleted");
        if (!forget(file(id, true))) throw new FileNotFoundException("cannot delete " + id);
        changed(parent(id));
    }

    private static boolean delete(File f) {
        return IosFileTree.delete(f);
    }

    static void shared(File f) {
        String failed = IosFileTree.share(f);
        if (failed != null) Log.w(TAG, "cannot share " + f + ": not " + failed);
    }

    private void changed(String parentId) {
        Context c = getContext();
        Uri uri = DocumentsContract.buildChildDocumentsUri(AUTHORITY, parentId);
        c.getContentResolver().notifyChange(uri, null, false);
    }

    private static boolean forget(File f) {
        String key = ownIdentity(f);
        if (key == null) return delete(f);
        java.io.FileDescriptor fd = null;
        long links = -1;
        try {
            fd = android.system.Os.open(f.getPath(),
                    android.system.OsConstants.O_RDONLY | android.system.OsConstants.O_CLOEXEC, 0);
            android.system.StructStat st = android.system.Os.fstat(fd);
            if (key.equals(st.st_dev + ":" + st.st_ino)) links = st.st_nlink;
            else {
                android.system.Os.close(fd);
                fd = null;
            }
        } catch (android.system.ErrnoException e) {
            fd = null;
        }
        final java.io.FileDescriptor held = fd;
        final long before = links;
        boolean gone = WRITES.deleted(key, () -> {
            if (!delete(f)) return false;
            if (held == null) return false;
            try {
                return android.system.Os.fstat(held).st_nlink < before;
            } catch (android.system.ErrnoException e) {
                return false;
            }
        });
        if (held != null) {
            try {
                android.system.Os.close(held);
            } catch (android.system.ErrnoException ignored) {
            }
        }
        return gone;
    }

    private static String ownIdentity(File f) {
        try {
            android.system.StructStat st = android.system.Os.lstat(f.getPath());
            return FileWrites.ownFile(st.st_mode) ? st.st_dev + ":" + st.st_ino : null;
        } catch (android.system.ErrnoException e) {
            return null;
        }
    }
}
