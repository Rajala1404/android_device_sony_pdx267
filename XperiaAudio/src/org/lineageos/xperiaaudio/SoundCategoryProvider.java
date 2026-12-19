/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.xperiaaudio;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.text.TextUtils;

import java.util.ArrayList;

/**
 * Adds the "Quality" category to Settings > Sound, as stock's
 * com.sonymobile.settings.CategoryProvider. Sony's SoundEnhancement puts its playback and
 * recording settings into this group (group_key sound_quality_category).
 *
 * Settings shows an entry without an activity, a pending intent or a switch as a category
 * (Tile.Type.GROUP); see SettingsLib's TileUtils and EntriesProvider.
 */
public class SoundCategoryProvider extends ContentProvider {

    private static final String METHOD_GET_ENTRY_DATA = "getEntryData";
    private static final String EXTRA_ENTRY_DATA = "entry_data";

    private static final String META_DATA_CATEGORY = "com.android.settings.category";
    private static final String META_DATA_KEYHINT = "com.android.settings.keyhint";
    private static final String META_DATA_ORDER = "com.android.settings.order";
    private static final String META_DATA_SEARCHABLE = "com.android.settings.searchable";
    private static final String META_DATA_SUMMARY = "com.android.settings.summary";
    private static final String META_DATA_TITLE = "com.android.settings.title";

    private static final String CATEGORY_SOUND = "com.android.settings.category.ia.sound";
    private static final String SOUND_QUALITY_CATEGORY = "sound_quality_category";

    // As stock: above the volume controls
    private static final int SOUND_QUALITY_ORDER = -300;

    @Override
    public boolean onCreate() {
        return true;
    }

    @Override
    public Bundle call(String method, String arg, Bundle extras) {
        if (!METHOD_GET_ENTRY_DATA.equals(method)) {
            return null;
        }

        final String key = extras != null ? extras.getString(META_DATA_KEYHINT) : null;
        if (TextUtils.isEmpty(key)) {
            final ArrayList<Bundle> entries = new ArrayList<>();
            entries.add(createSoundQualityCategory());

            final Bundle result = new Bundle();
            result.putParcelableArrayList(EXTRA_ENTRY_DATA, entries);
            return result;
        }

        return SOUND_QUALITY_CATEGORY.equals(key) ? createSoundQualityCategory() : null;
    }

    private static Bundle createSoundQualityCategory() {
        final Bundle entry = new Bundle();
        entry.putString(META_DATA_CATEGORY, CATEGORY_SOUND);
        entry.putString(META_DATA_KEYHINT, SOUND_QUALITY_CATEGORY);
        entry.putInt(META_DATA_TITLE, R.string.sound_quality_category_title);
        entry.putString(META_DATA_SUMMARY, "");
        entry.putInt(META_DATA_ORDER, SOUND_QUALITY_ORDER);
        // A header only: the entries in it are indexed by their own apps
        entry.putBoolean(META_DATA_SEARCHABLE, false);
        return entry;
    }

    @Override
    public Cursor query(Uri uri, String[] projection, String selection, String[] selectionArgs,
            String sortOrder) {
        throw new UnsupportedOperationException();
    }

    @Override
    public String getType(Uri uri) {
        throw new UnsupportedOperationException();
    }

    @Override
    public Uri insert(Uri uri, ContentValues values) {
        throw new UnsupportedOperationException();
    }

    @Override
    public int delete(Uri uri, String selection, String[] selectionArgs) {
        throw new UnsupportedOperationException();
    }

    @Override
    public int update(Uri uri, ContentValues values, String selection, String[] selectionArgs) {
        throw new UnsupportedOperationException();
    }
}
