package com.noxbit.noxbitengine;

import android.content.Context;
import android.content.DialogInterface;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.IBinder;
import android.os.StatFs;
import android.preference.CheckBoxPreference;
import android.preference.ListPreference;
import android.preference.Preference;
import android.preference.PreferenceFragment;
import android.preference.PreferenceManager;
import android.support.v4.content.FileProvider;
import android.support.v7.app.AlertDialog;
import android.support.v7.app.AppCompatActivity;
import android.os.Bundle;
import android.text.format.Formatter;
import android.util.Log;
import android.view.MenuItem;
import android.widget.Toast;

import java.io.File;
import java.io.InputStream;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.util.HashMap;
import java.util.Locale;
import java.util.Map;

public class SettingsActivity extends AppCompatActivity
{
    private static String TAG = "SettingsActivity";

    @Override
    protected void onCreate(Bundle savedInstanceState)
    {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_settings);

        /** Display the fragment as the main content */
        getFragmentManager().beginTransaction()
                .replace(android.R.id.content, new SettingsFragment())
                .commit();

        /** Set visible Action Bar and back arrow */
        getSupportActionBar().setDisplayHomeAsUpEnabled(true);
    }

    @Override
    public boolean onOptionsItemSelected(MenuItem item)
    {
        switch ( item.getItemId() )
        {
            /** Respond to the action bar's Up/Home button */
            case android.R.id.home:
                finish();
        }
        return super.onOptionsItemSelected(item);
    }

    public static class SettingsFragment extends PreferenceFragment implements Preference.OnPreferenceClickListener
    {
        /** Shared Preferences Settings */
        private SharedPreferences mSettings;
        private SharedPreferences.Editor mEditor;
        private String  mAppPath, mCachePath, mLogPath;

        /** UI references */
        private CheckBoxPreference mSystemStartPref, mAppStartPref, mTracePref, mLockPref;
        private ListPreference mAppPref;
        private Preference  mClearPref, mOpenLogPref, mDefPref, mAboutPref;

        @Override
        public void onCreate(Bundle savedInstanceState)
        {
            super.onCreate(savedInstanceState);
            Log.i(TAG, "onCreate()");
            addPreferencesFromResource(R.xml.layout_settings);

            /** Get Shared Preferences objects */
            mSettings = PreferenceManager.getDefaultSharedPreferences(getActivity());
            mEditor = mSettings.edit();

            /** Set UI references */
            mSystemStartPref = (CheckBoxPreference) findPreference(getString(R.string.prefs_systemstart));
            mAppStartPref = (CheckBoxPreference) findPreference(getString(R.string.prefs_autostart));
            mTracePref = (CheckBoxPreference) findPreference(getString(R.string.prefs_trace));
            mLockPref = (CheckBoxPreference) findPreference(getString(R.string.prefs_wakelock));
            mOpenLogPref = findPreference(getString(R.string.pref_title_show_log));
            mAppPref = (ListPreference) findPreference(getString(R.string.pref_title_app_path));
            mClearPref = findPreference(getString(R.string.pref_title_clear_cache));
            mDefPref = findPreference(getString(R.string.pref_title_defaults));
            mAboutPref = findPreference(getString(R.string.pref_title_about));

            /** Register onClick and onChange Listeners */
            mAppPref.setOnPreferenceChangeListener(new Preference.OnPreferenceChangeListener()
            {
                @Override
                public boolean onPreferenceChange(Preference pref, Object newValue)
                {
                    String path = newValue.toString();

                    /** Try to create folder */
                    File logPath = new File(path);
                    if ( !logPath.exists() && !logPath.mkdirs() ) {
                        Toast.makeText(getActivity(), getString(R.string.text_folder_error) + "'" + path + "'", Toast.LENGTH_LONG).show();
                        return true;
                    }

                    mLogPath = mAppPath = path;
                    mCachePath = mAppPath + "/cache";
                    mClearPref.setSummary(mCachePath);
                    mOpenLogPref.setSummary(mLogPath + "/" + getString(R.string.log_name));
                    mEditor.putString(getString(R.string.prefs_app_path), mAppPath);
                    mEditor.commit();
                    return true;
                }
            });
            mClearPref.setOnPreferenceClickListener(this);
            mOpenLogPref.setOnPreferenceClickListener(this);
            mDefPref.setOnPreferenceClickListener(this);
            mAboutPref.setOnPreferenceClickListener(this);
        }

        @Override
        public void onStart()
        {
            super.onStart();
            Log.i(TAG, "onStart()");

            /** Load setting from Shared Preferences */
            if ( (mAppPath = mSettings.getString(getString(R.string.prefs_app_path), "")).isEmpty() )
                mAppPath = getActivity().getExternalCacheDir().getPath().split("/cache")[0];
            mCachePath = mAppPath + "/cache";
            mLogPath = mAppPath;

            /** If app folder in unmounted device - set paths to default */
            File appPath = new File(mAppPath);
            if ( !appPath.exists() && !appPath.mkdirs() ) {
                mAppPath = getActivity().getExternalCacheDir().getPath().split("/cache")[0];
                mCachePath = mAppPath + "/cache";
                mLogPath = mAppPath;
                mEditor.putString(getString(R.string.prefs_app_path), mAppPath);
                mEditor.commit();
            }

            /** Get possible storage devices for saving cache */
            getStorageList();

            /** Set Summary texts */
            mClearPref.setSummary(mCachePath);
            mOpenLogPref.setSummary(mLogPath + "/" + getString(R.string.log_name));
        }

        @Override
        public boolean onPreferenceClick(Preference preference)
        {
            String key = preference.getKey();

            if ( key.equals(getString(R.string.pref_title_clear_cache)) )
            {
                MainActivity.clearCache(mCachePath);
                Toast.makeText(getActivity(), getString(R.string.text_cache_cleared), Toast.LENGTH_SHORT).show();
            }
            else if ( key.equals(getString(R.string.pref_title_show_log)) )
            {
                File logFile = new File(mLogPath + "/" + getString(R.string.log_name));
                if ( !logFile.exists() )
                    Toast.makeText(getActivity(), getString(R.string.text_log_not_exist), Toast.LENGTH_SHORT).show();
                else
                {
                    /** Prevent crashing if log file stored in removal storage on android N - issue 226707 */
                    if ( (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) &&
                            !logFile.getPath().equals(getActivity().getExternalCacheDir().getPath().split("/cache")[0] + "/" + getString(R.string.log_name)) )
                    {
                        Toast.makeText(getActivity(), getString(R.string.text_log_not_exist), Toast.LENGTH_SHORT).show();
                        return true;
                    }

                    Intent i = new Intent();
                    i.setAction(android.content.Intent.ACTION_VIEW);

                    /** file:// scheme is now not allowed to be attached with Intent on targetSdkVersion 24+ (Android Nougat+) */
                    if ( Build.VERSION.SDK_INT >= Build.VERSION_CODES.N ) {
                        Uri logUri = FileProvider.getUriForFile(getActivity(), getActivity().getApplicationContext().getPackageName() + ".provider", logFile);
                        i.setDataAndType(logUri, "text/plain");
                        i.setFlags(Intent.FLAG_GRANT_WRITE_URI_PERMISSION | Intent.FLAG_GRANT_READ_URI_PERMISSION);
                    }
                    else i.setDataAndType(Uri.fromFile(logFile), "text/plain");

                    startActivity(i);
                }
            }
            else if ( key.equals(getString(R.string.pref_title_defaults)) )
            {
                AlertDialog.Builder builder = new AlertDialog.Builder(getActivity());
                builder.setTitle(getString(R.string.pref_title_defaults));
                builder.setMessage(getString(R.string.pref_dialog_description_defaults));
                builder.setPositiveButton(getString(R.string.action_ok), new DialogInterface.OnClickListener() {
                    public void onClick(DialogInterface dialog, int id) {
                        restoreDefaultSettings();
                        Toast.makeText(getActivity(), getString(R.string.text_def_restored), Toast.LENGTH_SHORT).show();
                    }
                });
                builder.setNegativeButton(getString(R.string.action_cancel), null);
                builder.show();
            }
            else if ( key.equals(getString(R.string.pref_title_about)) )
            {
                AlertDialog.Builder builder = new AlertDialog.Builder(getActivity());
                builder.setTitle(getString(R.string.pref_dialog_title_about));
                builder.setMessage( getString(R.string.app_name_about) + "\n" +
                        getString(R.string.version) + ": " + BuildConfig.VERSION_NAME + "\n" +
                        getString(R.string.copyright) + "\n" +
                        getString(R.string.website) + "\n");
                builder.setPositiveButton(getString(R.string.action_ok), null);
                builder.show();
            }

            return true;
        }

        /**
         * Find all mounted storage devices and create Preference List of possible cache paths
         */
        private void getStorageList()
        {
            /**
             * Store available storage devices paths for caching
             * Key - Description or shortPath, value - fullPath
             */
            HashMap<String, String> paths = new HashMap<>();

            /** Create and set list of possible cache dirs */
            if ( Build.VERSION.SDK_INT >= Build.VERSION_CODES.KITKAT ) {
                /** For Android 4.4+ versions */
                try {
                    paths = getMountedStorages();
                } catch (Exception e) {
                    ((NoxBitApplication)getActivity().getApplication()).trackException(e, true);
                    e.printStackTrace();
                }
            }
            else {
                /**
                 * For Android versions less then 4.4 KitKat (but it works for 4.4+ versions)
                 * but we will use it only for 4.4-
                 */
                long blockSize, availableBlocks;
                String reg = "(?i).*vold.*(vfat|ntfs|exfat|fat32|ext3|ext4).*rw.*", res = "", space;
                StatFs stat;
                try {
                    /** Get list of mounted file systems via execute Linux command mount */
                    Process process = new ProcessBuilder().command("mount").redirectErrorStream(true).start();
                    process.waitFor();
                    InputStream is = process.getInputStream();
                    byte[] buffer = new byte[1024];

                    while ( is.read(buffer) != -1 )
                        res = res + new String(buffer);

                    is.close();

                } catch ( Exception e )
                    {e.printStackTrace();}

                /** Parse mount command result (empiric) */
                String[] lines = res.split("\n");
                for ( String line : lines ) {
                    if ( !line.toLowerCase(Locale.US).contains("asec") && line.matches(reg) ) {
                        String[] parts = line.split(" ");
                        for ( String part : parts ) {
                            if (part.startsWith("/") && !part.toLowerCase(Locale.US).contains("vold")) {

                                /** Get available memory of storage */
                                stat = new StatFs(part);
                                blockSize = stat.getBlockSize();
                                availableBlocks = stat.getAvailableBlocks();
                                space = Formatter.formatFileSize(getActivity(), availableBlocks * blockSize);

                                /** Add storage info to list */
                                paths.put(part + " (" + space + " available)", part + "/Android/data/" + getString(R.string.package_name));
                            }
                        }
                    }
                }
            }

            /** Prepare entries for ListPreference */
            CharSequence[] entries = new CharSequence[paths.size()];
            CharSequence[] entryValues = new CharSequence[paths.size()];
            int i = 0;
            for ( Map.Entry entry : paths.entrySet() ) {
                entries[i] = entry.getKey().toString();
                entryValues[i++] = entry.getValue().toString();
            }

            /** Set entries to ListPreference */
            mAppPref.setEntries(entries);
            mAppPref.setEntryValues(entryValues);
            mAppPref.setValue(mAppPath);
        }

        /**
         * Restore all settings to default values and update GUI
         */
        private void restoreDefaultSettings()
        {
            /** Reset values in SharedPreferences */
            mEditor.clear();

            mEditor.putBoolean(getString(R.string.prefs_systemstart), false);
            mEditor.putBoolean(getString(R.string.prefs_autostart), false);
            mEditor.putBoolean(getString(R.string.prefs_trace), false);
            mEditor.putBoolean(getString(R.string.prefs_wakelock), false);
            mEditor.putBoolean(getString(R.string.prefs_signed), false);

            mEditor.putString(getString(R.string.prefs_email), "");
            mEditor.putString(getString(R.string.prefs_uid), getString(R.string.def_uid));
            mEditor.putString(getString(R.string.prefs_pwd), getString(R.string.def_pwd));

            mEditor.putString(getString(R.string.prefs_config_path), getActivity().getFilesDir().getPath());
            mEditor.putString(getString(R.string.prefs_app_path), mAppPath = getActivity().getExternalCacheDir().getPath().split("/cache")[0]);
            mCachePath = mAppPath + "/cache";
            mLogPath = mAppPath;

            mEditor.commit();

            /** Update GUI */
            mSystemStartPref.setChecked(false);
            mAppStartPref.setChecked(false);
            mTracePref.setChecked(false);
            mLockPref.setChecked(false);
            mAppPref.setValue(mAppPath);
            mClearPref.setSummary(mCachePath);
            mOpenLogPref.setSummary(mLogPath + "/" + getString(R.string.log_name));
        }

        /**
         * Get all storage devices including removable (SDcard, USB, HDD etc) as Map - Description:FullPath
         * @return Map of mounted storage devices
         */
        private HashMap<String, String> getMountedStorages() throws ClassNotFoundException, InvocationTargetException, IllegalAccessException, NoSuchMethodException
        {
            /** Map for return */
            HashMap<String, String> storages = new HashMap<>();

            /** At first we need to Mount Service for getting all mounted storage devices information */
            Method getService = Class.forName("android.os.ServiceManager").getDeclaredMethod("getService", String.class);
            if ( !getService.isAccessible() )
                getService.setAccessible(true);
            IBinder service = (IBinder) getService.invoke(null, "mount");

            Method asInterface = Class.forName("android.os.storage.IMountService$Stub").getDeclaredMethod("asInterface", IBinder.class);
            if ( !asInterface.isAccessible() )
                asInterface.setAccessible(true);
            Object mountService = asInterface.invoke(null, service);

            Object[] storageVolumes;

            /** Now we need to get Volumes list */
            if ( Build.VERSION.SDK_INT >= Build.VERSION_CODES.M ) {
                String packageName = getActivity().getPackageName();
                int uid = 0;
                try {
                    uid = getActivity().getPackageManager().getPackageInfo(packageName, 0).applicationInfo.uid;
                } catch (PackageManager.NameNotFoundException e) {
                    e.printStackTrace();
                }

                Method getVolumeList = mountService.getClass().getDeclaredMethod("getVolumeList", int.class, String.class, int.class);
                if ( !getVolumeList.isAccessible() )
                    getVolumeList.setAccessible(true);
                storageVolumes = (Object[]) getVolumeList.invoke(mountService, uid, packageName, 0);
            }
            else {
                Method getVolumeList = mountService.getClass().getDeclaredMethod("getVolumeList");
                if ( !getVolumeList.isAccessible() )
                    getVolumeList.setAccessible(true);
                storageVolumes = (Object[]) getVolumeList.invoke(mountService, (Object[]) null);
            }

            long blockSize, availableBlocks;
            String state, description, path, space;
            Method getState, getPath, getDescription;
            StatFs stat;

            for ( Object storageVolume : storageVolumes ) {
                Class<?> cls = storageVolume.getClass();

                /** Reflect State method - storage is mounted or not */
                getState = cls.getDeclaredMethod("getState");
                if ( !getState.isAccessible() )
                    getState.setAccessible(true);
                state = (String) getState.invoke(storageVolume, (Object[]) null);

                /** We must skip all unmounted devices for prevent io errors */
                if ( !state.equals("mounted") )
                    continue;

                /** Reflect Description method and get storage Label/Description */
                getDescription = cls.getMethod("getDescription", new Class[]{Context.class});
                if ( !getDescription.isAccessible() )
                    getDescription.setAccessible(true);
                description = (String) getDescription.invoke(storageVolume, getActivity());

                /** Reflect Path method and get storage full mounted path */
                getPath = cls.getDeclaredMethod("getPath");
                if (!getPath.isAccessible())
                    getPath.setAccessible(true);
                path = (String) getPath.invoke(storageVolume, (Object[]) null);

                /** Get available memory of storage */
                stat = new StatFs(path);
                blockSize = stat.getBlockSize();
                availableBlocks = stat.getAvailableBlocks();
                space = Formatter.formatFileSize(getActivity(), availableBlocks * blockSize);

                /** Add storage info to list */
                storages.put(description + " (" + space + " available)", path + "/Android/data/" + getString(R.string.package_name));
            }

            return storages;
        }
    }
}
