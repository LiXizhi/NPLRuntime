package com.tatfook.paracraft;

import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.UUID;

final class AudioDocument {
    static Intent choose() {
        return new Intent(Intent.ACTION_OPEN_DOCUMENT)
                .addCategory(Intent.CATEGORY_OPENABLE)
                .setType("*/*")
                .putExtra(Intent.EXTRA_MIME_TYPES, new String[]{"audio/*", "application/ogg"});
    }

    // Document providers do not have to expose a filesystem path.
    static String stage(Context context, Uri uri) throws IOException {
        ContentResolver resolver = context.getContentResolver();
        String name = null;
        try (Cursor cursor = resolver.query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (cursor != null && cursor.moveToFirst()) name = cursor.getString(0);
        }
        if (name == null || !name.matches("(?i)[^/\\\\]+\\.(mp3|ogg|wav|mid)"))
            throw new IOException("Invalid audio document name");
        File dir = new File(context.getCacheDir(), "audio-" + UUID.randomUUID());
        if (!dir.mkdir()) throw new IOException("Cannot create audio cache");
        File target = new File(dir, name);
        try (InputStream in = resolver.openInputStream(uri);
             FileOutputStream out = new FileOutputStream(target)) {
            if (in == null) throw new IOException("Unreadable audio document");
            byte[] buffer = new byte[65536];
            for (int n; (n = in.read(buffer)) != -1;) out.write(buffer, 0, n);
        } catch (IOException | RuntimeException e) {
            target.delete();
            dir.delete();
            throw e;
        }
        return target.getAbsolutePath();
    }
}
