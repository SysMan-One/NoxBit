package com.noxbit.noxbitengine;

import android.content.Context;
import android.content.BroadcastReceiver;
import android.content.Intent;
import android.content.SharedPreferences;
import android.preference.PreferenceManager;

public class BootCompleted extends BroadcastReceiver
{
    @Override
    public void onReceive(Context context, Intent intent)
    {
        /** Get needed shared preference settings */
        SharedPreferences settings = PreferenceManager.getDefaultSharedPreferences(context);
        boolean systemStart = settings.getBoolean(context.getString(R.string.prefs_systemstart), false);
        String configPath = settings.getString(context.getString(R.string.prefs_config_path), context.getFilesDir().getAbsolutePath());

        /** We double check here for only boot complete event */
        if ( intent.getAction().equalsIgnoreCase(Intent.ACTION_BOOT_COMPLETED) && systemStart ) {
            /** Here we start the NoxBit service */
            Intent serviceIntent = new Intent(context, NoxBitService.class);
            serviceIntent.putExtra(context.getString(R.string.config), configPath + "/" + context.getString(R.string.config_name));
            context.startService(serviceIntent);
        }
    }
}
