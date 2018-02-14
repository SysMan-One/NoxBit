package com.noxbit.noxbitengine;

import android.Manifest;
import android.app.ActivityManager;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.preference.PreferenceManager;
import android.support.v4.app.ActivityCompat;
import android.support.v4.content.ContextCompat;
import android.support.v7.app.AppCompatActivity;
import android.os.Bundle;
import android.util.Log;
import android.view.Menu;
import android.view.MenuItem;
import android.view.View;
import android.widget.Button;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.util.Iterator;

public class MainActivity extends AppCompatActivity
{
    /** Some constants */
    private static String TAG = "MainActivity";
    public static final int PERMISSIONS_REQUEST_WRITE_EXTERNAL_STORAGE = 0;
    //public static final int LOGIN_FORM_RESULT = 1;
    //public static final int SETTINGS_FORM_RESULT = 2;
    //public static final int TORRENT_FORM_RESULT = 3;

    /** UI references */
    private TextView mSignView;
    private Button   mStartStopButton;

    /** Settings for Activity */
    private SharedPreferences mSettings;
    private String  mUid, mEmail;
    private boolean mSigned, mServiceStarted = false, mGranted = false;

    /** For receiving messages from NoxBit Service */
    private BroadcastReceiver mBrReceiver = null;

    @Override
    protected void onCreate(Bundle savedInstanceState)
    {
        super.onCreate(savedInstanceState);
        Log.i(TAG, "onCreate()");
        setContentView(R.layout.activity_main);

        /** Check and request permissions */
        mGranted = checkPermissions();

        /** Set up the main form */
        mSignView = (TextView) findViewById(R.id.signed);
        mStartStopButton = (Button) findViewById(R.id.start_stop_button);

        /** Set onClickListener */
        mStartStopButton.setOnClickListener(new View.OnClickListener()
        {
            @Override
            public void onClick(View v)
            {
                Button button = (Button)v;
                Intent intent = new Intent(getApplicationContext(), NoxBitService.class);

                if ( !mServiceStarted ) {
                    startService(intent);
                    button.setText(getString(R.string.action_starting));
                }
                else {
                    stopService(intent);
                    button.setText(getString(R.string.action_stopping));
                }
                button.setEnabled(false);
            }
        });

        /** Create Intent filter for receiving messages from HypervisorService */
        IntentFilter filter = new IntentFilter();
        filter.addAction(getString(R.string.service_started));
        filter.addAction(getString(R.string.service_stopped));

        /** Create Receiver for processed receiving messages */
        mBrReceiver = new BroadcastReceiver()
        {
            @Override
            public void onReceive(Context context, Intent intent)
            {
                if( intent.getAction().equals(getString(R.string.service_started)) ) {
                    mStartStopButton.setText(getString(R.string.action_stop_engine));
                    Toast.makeText(MainActivity.this, getString(R.string.service_started), Toast.LENGTH_SHORT).show();
                    mServiceStarted = true;
                }
                else if( intent.getAction().equals(getString(R.string.service_stopped)) ) {
                    mStartStopButton.setText(getString(R.string.action_start_engine));
                    Toast.makeText(MainActivity.this, getString(R.string.service_stopped), Toast.LENGTH_SHORT).show();
                    mServiceStarted = false;
                }
                mStartStopButton.setEnabled(true);
            }
        };

        /** Register receiver */
        registerReceiver(mBrReceiver, filter);

        /** Open SharedPreferences for initialize/load settings */
        PreferenceManager.setDefaultValues(this, R.xml.layout_settings, false);
        mSettings = PreferenceManager.getDefaultSharedPreferences(this);

        /** Start Engine if option set */
        if ( mGranted && mSettings.getBoolean(getString(R.string.prefs_autostart), false) )
            startService(new Intent(getApplicationContext(), NoxBitService.class));
    }

    @Override
    protected void onStart()
    {
        // Invoke after onCreate() or after Activity was reinitialized (after onStop)
        super.onStart();
        Log.i(TAG, "onStart()");

        /** Display current signed Login */
        mSigned = mSettings.getBoolean(getString(R.string.prefs_signed), false);

        if ( mSigned ) {
            mEmail = mSettings.getString(getString(R.string.prefs_email), "");
            mUid = mSettings.getString(getString(R.string.prefs_uid), "");
            if ( mEmail.isEmpty() ) mEmail = "-";
            if ( mUid.isEmpty() ) mUid = "-";
            mSignView.setText(getString(R.string.text_signed) + " : " + mEmail + "/" + mUid);
        }
        else mSignView.setText(getString(R.string.text_not_signed));

        /** Check Service is already running when App launched */
        if ( (mServiceStarted = isServiceRunning(getString(R.string.text_service_name))) )
            mStartStopButton.setText(getString(R.string.action_stop_engine));
        else mStartStopButton.setText(getString(R.string.action_start_engine));
    }

    @Override
    public boolean onCreateOptionsMenu(Menu menu)
    {
        getMenuInflater().inflate(R.menu.menu_main, menu);
        return true;
    }

    @Override
    public boolean onOptionsItemSelected(MenuItem item)
    {
        Intent intent;
        switch ( item.getItemId() )
        {
            case R.id.action_sign_in:
                intent = new Intent(MainActivity.this, LoginActivity.class);
                startActivity(intent);
                return true;

            /*case R.id.action_torrent:
                intent = new Intent(MainActivity.this, BrowseActivity.class);
                intent.putExtra(getString(R.string.param_path), Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS).getAbsolutePath());
                startActivityForResult(intent, BROWSE_FORM_RESULT_TORRENT);
                return true;*/

            case R.id.action_settings:
                intent = new Intent(MainActivity.this, SettingsActivity.class);
                startActivity(intent);
                return true;

            default:
                return super.onOptionsItemSelected(item);
        }
    }

    @Override
    protected void onDestroy()
    {
        super.onDestroy();
        Log.i(TAG, "onDestroy()");
        if ( mBrReceiver != null )
            unregisterReceiver(mBrReceiver);
    }

    /**
     * Check permissions for native STM-Hypervisor: NETWORK(automatically) and WRITE_EXTERNAL_STORAGE
     */
    private boolean checkPermissions()
    {
    boolean result = false;

        if ( ContextCompat.checkSelfPermission(this, Manifest.permission.WRITE_EXTERNAL_STORAGE) != PackageManager.PERMISSION_GRANTED ) {
            /** Should we show an explanation? */
            if ( ActivityCompat.shouldShowRequestPermissionRationale(this, Manifest.permission.WRITE_EXTERNAL_STORAGE) ) {
                /**
                 * Show an explanation to the user *asynchronously* -- don't block
                 * this thread waiting for the user's response! After the user
                 * sees the explanation, try again to request the permission
                 */
                ActivityCompat.requestPermissions(this, new String[]{Manifest.permission.WRITE_EXTERNAL_STORAGE}, PERMISSIONS_REQUEST_WRITE_EXTERNAL_STORAGE);
            }
            else {
                /** No explanation needed, we can request the permission */
                ActivityCompat.requestPermissions(this, new String[]{Manifest.permission.WRITE_EXTERNAL_STORAGE}, PERMISSIONS_REQUEST_WRITE_EXTERNAL_STORAGE);
            }
        }
        else result = true;

        return result;
    }

    /**
     * Clear cache files
     */
    public static void clearCache(String cachePath)
    {
        if ( (cachePath == null) || (cachePath.isEmpty()) )
            return;

        File[] Filelist = new File(cachePath).listFiles();
        for ( File file : Filelist )
            if ( file.isFile() && file.getName().endsWith(".dat") )
                file.delete();
    }

    /**
     * Callback for requestPermissions function
     * @param requestCode
     * @param permissions
     * @param grantResults
     */
    @Override
    public void onRequestPermissionsResult(int requestCode, String permissions[], int[] grantResults)
    {
        switch ( requestCode )
        {
            case PERMISSIONS_REQUEST_WRITE_EXTERNAL_STORAGE:
            {
                /** If request is cancelled, the result arrays are empty */
                if ( grantResults.length > 0 && grantResults[0] == PackageManager.PERMISSION_GRANTED ) {
                    /** Permission was granted */
                    return;
                }
                else {
                    /** Permission denied, exit application */
                    Toast.makeText(this, getString(R.string.app_name)+ ": " + getString(R.string.text_no_permission), Toast.LENGTH_SHORT).show();
                    finish();
                }
            }
            /**
             * other 'case' lines to check for other
             * permissions this app might request
             */
        }
    }

    /**
     * Get results from Login or Browse Activity
     * @param requestCode
     * @param resultCode
     * @param data
     */
    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data)
    {
        super.onActivityResult(requestCode, resultCode, data);


        int e = new int[4][8].length;

/*        switch ( requestCode )
        {
            case LOGIN_FORM_RESULT:
                if ( resultCode == RESULT_OK ) {

                }
                break;

            case TORRENT_FORM_RESULT:
                if ( resultCode == RESULT_OK )
                {
                    /** TODO Create m3u8 file and save it to internal Cache directory
                     * #EXTM3U
                     * #PLAYLIST: A NoxBit Streaming file
                     * #EXTINF: <time duration>, <file name>
                     * http://127.0.0.1:6689/movie?cid=0&tf="/path/to/torrent/file"&src="video_filename"

                }
                break;

        }

*/
    }

    /**
     * Check if Noxbit Service is already running
     * @param serviceName - name of NoxBit Service
     * @return status of checking
     */
    private boolean isServiceRunning(String serviceName)
    {
        boolean serviceRunning = false;

        ActivityManager am = (ActivityManager) this.getSystemService(ACTIVITY_SERVICE);
        Iterator<ActivityManager.RunningServiceInfo> i = am.getRunningServices(500).iterator();

        while ( i.hasNext() )
        {
            ActivityManager.RunningServiceInfo runningServiceInfo = i.next();
            String svcName = runningServiceInfo.service.getClassName();

            if( svcName.equals(serviceName) )
            {
                serviceRunning = true;

                if( runningServiceInfo.foreground )
                {
                    //service run in foreground
                }
            }
        }
        return serviceRunning;
    }
}
