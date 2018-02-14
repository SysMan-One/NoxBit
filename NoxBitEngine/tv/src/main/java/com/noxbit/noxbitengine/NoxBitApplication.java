package com.noxbit.noxbitengine;

import android.app.Application;
import android.util.Log;

import com.google.android.gms.analytics.ExceptionParser;
import com.google.android.gms.analytics.ExceptionReporter;
import com.google.android.gms.analytics.GoogleAnalytics;
import com.google.android.gms.analytics.HitBuilders;
import com.google.android.gms.analytics.Tracker;

import java.io.PrintWriter;
import java.io.StringWriter;


/**
 * Created by Artem R. Laishev on 24.02.2017.
 *
 * DESCRIPTION:
 *      Contains implementation of Google Analytics V4
 */
public class NoxBitApplication extends Application
{
    private static String TAG = "NoxBitApplication";
    private Tracker mTracker;

    @Override
    public void onCreate()
    {
        super.onCreate();
        Log.i(TAG, "onCreate()");

        getDefaultTracker();

        /**
         * Change uncaught exception parser...
         * Note: Checking uncaughtExceptionHandler type can be useful if clearing ga_trackingId during development to disable analytics - avoid NullPointerException.
         */
        Thread.UncaughtExceptionHandler uncaughtExceptionHandler = Thread.getDefaultUncaughtExceptionHandler();
        if ( uncaughtExceptionHandler instanceof ExceptionReporter ) {
            ExceptionReporter exceptionReporter = (ExceptionReporter) uncaughtExceptionHandler;
            exceptionReporter.setExceptionParser(new AnalyticsExceptionParser());
        }
    }

    synchronized public Tracker getDefaultTracker()
    {
        if ( mTracker == null ) {
            GoogleAnalytics analytics = GoogleAnalytics.getInstance(this);
            // To enable debug logging use: adb shell setprop log.tag.GAv4 DEBUG
            mTracker = analytics.newTracker(R.xml.app_tracker);
        }
        return mTracker;
    }

    public void trackException(Exception e, boolean fatal)
    {
        StringWriter trace = new StringWriter();
        e.printStackTrace(new PrintWriter(trace));
        trace.toString();

        if ( e != null ) {
            mTracker.send(new HitBuilders.ExceptionBuilder()
                    .setDescription("Thread: " + Thread.currentThread().getName() + ", Exception: " + trace)
                        /*    new StandardExceptionParser(this, null)
                              .getDescription(Thread.currentThread().getName(), e))*/
                    .setFatal(fatal).build());
        }
    }

    public class AnalyticsExceptionParser implements ExceptionParser
    {
        /*
         * (non-Javadoc)
         * @see com.google.analytics.tracking.android.ExceptionParser#getDescription(java.lang.String, java.lang.Throwable)
         */
        public String getDescription(String p_thread, Throwable p_throwable)
        {
            StringWriter trace = new StringWriter();
            p_throwable.printStackTrace(new PrintWriter(trace));
            trace.toString();

            return "Thread: " + p_thread + ", Exception: " + trace;
        }
    }
}
