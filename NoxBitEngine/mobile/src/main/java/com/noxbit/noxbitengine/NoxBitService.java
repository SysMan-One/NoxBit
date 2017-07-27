package com.noxbit.noxbitengine;

import android.app.Notification;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.BitmapFactory;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.PowerManager;
import android.preference.PreferenceManager;
import android.widget.Toast;

import com.google.android.gms.analytics.HitBuilders;
import com.google.android.gms.analytics.Tracker;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;


/**
 * Created by Artem R. Laishev on 24.10.2016.
 *
 * DESCRIPTION:
 *      Wrapper for native STM-Hypervisor module
 */
public class NoxBitService extends Service
{
    private static String TAG = "NoxBitService";

    /** Settings for Service */
    private SharedPreferences mSettings;
    private SharedPreferences.Editor mEditor;
    private static boolean mStarted = false, mNotify = false;
    private String mConfigFile, mAppPath;
    private boolean mLock;

    private Thread mHipervisorThread = null,
                mNotifyThread = null;
    private NoxBitApplication mNoxBitApp;
    private Tracker mTracker;
    private PowerManager.WakeLock wl;

    @Override
    public IBinder onBind(Intent intent)
    {
        // TODO: Return the communication channel to the service.
        throw new UnsupportedOperationException("Not yet implemented");
    }

    @Override
    public void onCreate()
    {
        System.loadLibrary("STM-Hypervisor");

        //start tracing to "/sdcard/noxbit.trace"
        //Debug.startMethodTracing("noxbit");

        /** Obtain the shared Tracker instance */
        mNoxBitApp = (NoxBitApplication) getApplication();
        mTracker = mNoxBitApp.getDefaultTracker();

        mSettings = PreferenceManager.getDefaultSharedPreferences(this);
        mEditor = mSettings.edit();
        mLock = mSettings.getBoolean(getString(R.string.prefs_wakelock), false);

        /** Perform CPU frequency lock */
        if ( mLock ) {
            PowerManager pm = (PowerManager) getSystemService(Context.POWER_SERVICE);
            wl = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, getString(R.string.text_service_name));
            wl.acquire();
        }

        /** Create starting Main Activity intent if user click on notification */
        Intent intent = new Intent(getApplicationContext(), MainActivity.class);
        intent.setFlags(intent.FLAG_ACTIVITY_CLEAR_TOP | intent.FLAG_ACTIVITY_SINGLE_TOP);
        PendingIntent pendingIntent = PendingIntent.getActivity(getApplicationContext(), 0, intent, 0);

        /** Set Notification when Service will be started as foreground */
        Notification.Builder builder = new Notification.Builder(this);
        builder.setLargeIcon(BitmapFactory.decodeResource(getResources(), R.mipmap.ic_launcher));
        builder.setSmallIcon(R.mipmap.status_bar_icon);
        builder.setTicker(getString(R.string.notification_ticker));
        builder.setContentTitle(getString(R.string.notification_title));
        builder.setContentText(getString(R.string.notification_text));
        builder.setContentIntent(pendingIntent);

        Notification notification;

        if ( Build.VERSION.SDK_INT < 16 )
            notification = builder.getNotification();
        else notification = builder.build();

        startForeground(777, notification);
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId)
    {
        /** Is it second launch while previous onStartCommand() not finished yet */
        if ( (flags & START_FLAG_RETRY) != 0 )
            return Service.START_NOT_STICKY;

        /** Prevent secondary launch Service by using multiple StartService() */
        if ( mStarted )
            return Service.START_NOT_STICKY;
        mStarted = true;

        /** Optional - Get path to config file */
        if ( !intent.hasExtra(getString(R.string.config)) )
            createConfig();
        else mConfigFile = intent.getStringExtra(getString(R.string.config));

        /** Create native STM-Hypervisor and notifications thread */
        startHypervisorThread();
        startNotifyThread();

        /** Send Google Analytics */
        mTracker.setScreenName(getString(R.string.text_service_name));
        mTracker.send(new HitBuilders.ScreenViewBuilder().build());

        /** Notify Activity about starting Service */
        Intent notify = new Intent(getString(R.string.service_started));
        sendBroadcast(notify);

        return Service.START_NOT_STICKY;
    }

    @Override
    public void onDestroy()
    {
        /** Stop all threads */
        mNotify = false;
        stopHypervisor();
        try {
            mHipervisorThread.join(3000);
            mNotifyThread.join(3000);
        }
        catch ( InterruptedException e )
        { e.printStackTrace(); }

        if ( (mAppPath != null) && !mAppPath.isEmpty() ) {
            String cachePath = mAppPath + "/cache";
            MainActivity.clearCache(cachePath);
        }

        /** Unset CPU WakeLock option */
        if ( mLock )
            wl.release();

        /** Notify Activity about stopping Service */
        Intent notify = new Intent(getString(R.string.service_stopped));
        sendBroadcast(notify);

        // stop tracing
        //Debug.stopMethodTracing();

        /** Terminates the currently running Java Virtual Machine. It`s not the best solution, but.. */
        System.exit(0);
    }

    private void createConfig()
    {
        mConfigFile = getFilesDir().getPath() + "/" + getString(R.string.config_name);

        /** If app folder in unmounted device - set paths to default */
        if ( (mAppPath = mSettings.getString(getString(R.string.prefs_app_path), "")).isEmpty() )
            mAppPath = getExternalCacheDir().getPath().split("/cache")[0];

        File appPath = new File(mAppPath);
        if ( !appPath.exists() && !appPath.mkdirs() ) {
            mAppPath = getExternalCacheDir().getPath().split("/cache")[0];
            mEditor.putString(getString(R.string.prefs_app_path), mAppPath);
            mEditor.commit();
        }

        String text =
                "-version=Android" + Build.VERSION.SDK_INT + ", NoxBit-" + BuildConfig.VERSION_NAME + "\n" +
                "-uid=" + mSettings.getString(getString(R.string.prefs_uid), getString(R.string.def_uid)) + "\n" +
                "-pwd=" + mSettings.getString(getString(R.string.prefs_pwd), getString(R.string.def_pwd)) + "\n" +
                "-dir=" + mAppPath + "/cache\n" +
                "-log=" + mAppPath + "/" + getString(R.string.log_name) + "\n";

        if ( mSettings.getBoolean(getString(R.string.prefs_trace), false) )
                text += "-trace\n";

        /** Create config file for native STM-Hypervisor */
        FileOutputStream config;
        try {
            //config = openFileOutput(getString(R.string.config_name), Context.MODE_PRIVATE);
            config = new FileOutputStream(new File(mConfigFile), false); // true will be same as Context.MODE_APPEND
            config.write(text.getBytes("US-ASCII"));
            config.close();
        }
        catch ( IOException e ) {
            ((NoxBitApplication) getApplication()).trackException(e, true);
            e.printStackTrace();
        }
    }

    private void startHypervisorThread()
    {
        /** Create new thread, which implements STM-Hypervisor logic */
        mHipervisorThread = new Thread(new Runnable()
        {
            public void run()
            {
                /** Start Native Hypervisor */
                startHypervisor(mConfigFile);
                stopSelf();
            }
        });
        mHipervisorThread.start();
    }

    private void startNotifyThread()
    {
        final Handler handler = new Handler();

        /** This thread show toast notifications about working NoxBit Engine */
        mNotify = true;
        mNotifyThread = new Thread(new Runnable() {
            public void run()
            {
                /** Main loop of receiving new messages from Native Layer */
                while ( mNotify ) {
                    final String msg = getMessage();

                    if ( (msg != null) && !msg.isEmpty() )
                        handler.post(new Runnable() {
                            public void run() {
                                Toast.makeText(getApplicationContext(), getString(R.string.app_name)+ ": " + msg, Toast.LENGTH_SHORT).show();
                            }
                        });

                    try { Thread.sleep(1000); }
                    catch ( InterruptedException e )
                    { e.printStackTrace();}
                }
            }
        });
        mNotifyThread.start();
    }

    /**
     * Start native STM-Hypervisor module
     * @param path - absolute path to config file
     * @return status of finished working
     */
    private native int startHypervisor(String path);

    /**
     * Stop Native STM-Hypervisor
     */
    private native void stopHypervisor();

    /**
     * Get message from queue for displaying notification
     */
    private native String getMessage();

}
