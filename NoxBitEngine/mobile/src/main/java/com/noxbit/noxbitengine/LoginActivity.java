package com.noxbit.noxbitengine;

import android.animation.Animator;
import android.animation.AnimatorListenerAdapter;
import android.content.SharedPreferences;
import android.os.Handler;
import android.preference.PreferenceManager;
import android.support.v7.app.AppCompatActivity;
import android.os.AsyncTask;
import android.os.Bundle;
import android.text.TextUtils;
import android.util.Base64;
import android.util.Log;
import android.view.KeyEvent;
import android.view.MenuItem;
import android.view.View;
import android.view.View.OnClickListener;
import android.view.inputmethod.EditorInfo;
import android.widget.Button;
import android.widget.EditText;
import android.widget.TextView;
import android.widget.Toast;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.net.HttpURLConnection;
import java.net.URL;

import javax.net.ssl.HttpsURLConnection;
import javax.net.ssl.SSLHandshakeException;

/**
 * A login screen that offers login via uid/password.
 */
public class LoginActivity extends AppCompatActivity
{
    private static String TAG = "LoginActivity";

    /** Keep track of the login task to ensure we can cancel it if requested */
    private UserLoginTask mAuthTask = null;

    /** Shared Preferences Settings */
    private SharedPreferences mSettings;
    private SharedPreferences.Editor mEditor;
    private boolean mSigned;

    /** UI references */
    private EditText mLoginView;
    private EditText mPasswordView;
    private View mProgressView;
    private View mLoginFormView;

    @Override
    protected void onCreate(Bundle savedInstanceState)
    {
        super.onCreate(savedInstanceState);
        Log.i(TAG, "onCreate()");
        setContentView(R.layout.activity_login);

        /** Set up the login form */
        mLoginView = (EditText) findViewById(R.id.login);
        mPasswordView = (EditText) findViewById(R.id.password);
        mPasswordView.setOnEditorActionListener(new TextView.OnEditorActionListener()
        {
            @Override
            public boolean onEditorAction(TextView textView, int id, KeyEvent keyEvent)
            {
                if ( id == R.id.login || id == EditorInfo.IME_NULL)
                {
                    attemptLogin();
                    return true;
                }
                return false;
            }
        });

        Button mSignInButton = (Button) findViewById(R.id.sign_in_button);
        mSignInButton.setOnClickListener(new OnClickListener()
        {
            @Override
            public void onClick(View view)
            {
                attemptLogin();
            }
        });

        mLoginFormView = findViewById(R.id.login_form);
        mProgressView = findViewById(R.id.login_progress);

        /** Get Shared Preferences objects */
        mSettings = PreferenceManager.getDefaultSharedPreferences(this);
        mEditor = mSettings.edit();
        mSigned = mSettings.getBoolean(getString(R.string.prefs_signed), false);

        /** Show previous account data if exist */
        if ( mSigned ) {
            String login = mSettings.getString(getString(R.string.prefs_email), "");
            if ( login.isEmpty() ) login = mSettings.getString(getString(R.string.prefs_uid), "");
            mLoginView.setText(login);
            mPasswordView.setText(mSettings.getString(getString(R.string.prefs_pwd), ""));
        }

        /** Set visible Action Bar and back arrow */
        getSupportActionBar().setDisplayHomeAsUpEnabled(true);
    }

    @Override
    public boolean onOptionsItemSelected(MenuItem item)
    {
        switch ( item.getItemId() )
        {
            // Respond to the action bar's Up/Home button
            case android.R.id.home:
                finish();
        }
        return super.onOptionsItemSelected(item);
    }

    /**
     * Attempts to sign in the account specified by the login form.
     * If there are form errors (invalid uid, missing fields, etc.), the
     * errors are presented and no actual login attempt is made.
     */
    private void attemptLogin()
    {
        if ( mAuthTask != null )
            return;

        /** Reset errors */
        mLoginView.setError(null);
        mPasswordView.setError(null);

        /** Store values at the time of the login attempt */
        String login = mLoginView.getText().toString();
        String password = mPasswordView.getText().toString();

        boolean cancel = false;
        View focusView = null;

        /** Check for a valid password, if the user entered one */
        if ( !TextUtils.isEmpty(password) && !isPasswordValid(password) ) {
            mPasswordView.setError(getString(R.string.error_invalid_password));
            focusView = mPasswordView;
            cancel = true;
        }

        /** Check for a valid uid */
        if ( TextUtils.isEmpty(login) ) {
            mLoginView.setError(getString(R.string.error_field_required));
            focusView = mLoginView;
            cancel = true;
        }
        else if ( !isLoginValid(login) ) {
            mLoginView.setError(getString(R.string.error_invalid_login));
            focusView = mLoginView;
            cancel = true;
        }

        if ( cancel ) {
            /**
             * There was an error; don't attempt login and focus the first
             * form field with an error
             */
            focusView.requestFocus();
        }
        else {
            /**
             * Show a progress spinner, and kick off a background task to
             * perform the user login attempt
             */
            showProgress(true);
            mAuthTask = new UserLoginTask(login, password);
            mAuthTask.execute((Void) null);
        }
    }

    private boolean isLoginValid(String login)
    {
        return !login.isEmpty();
    }

    private boolean isPasswordValid(String password)
    {
        //TODO: Replace this with your own logic
        return password.length() > 4;
    }

    /** Shows the progress UI and hides the login form */
    private void showProgress(final boolean show)
    {
        int shortAnimTime = getResources().getInteger(android.R.integer.config_shortAnimTime);

        mLoginFormView.setVisibility(show ? View.GONE : View.VISIBLE);
        mLoginFormView.animate().setDuration(shortAnimTime).alpha(show ? 0 : 1).setListener(new AnimatorListenerAdapter()
        {
            @Override
            public void onAnimationEnd(Animator animation)
            {
                mLoginFormView.setVisibility(show ? View.GONE : View.VISIBLE);
            }
        });

        mProgressView.setVisibility(show ? View.VISIBLE : View.GONE);
        mProgressView.animate().setDuration(shortAnimTime).alpha(show ? 1 : 0).setListener(new AnimatorListenerAdapter()
        {
            @Override
            public void onAnimationEnd(Animator animation) {
                mProgressView.setVisibility(show ? View.VISIBLE : View.GONE);
            }
        });
    }

    /**
     * Represents an asynchronous login/registration task used to authenticate
     * the user.
     */
    public class UserLoginTask extends AsyncTask<Void, Void, Boolean>
    {
        private String mLogin, mPassword, mUid, mResult;

        UserLoginTask(String login, String password)
        {
            mResult = "";
            mUid = "";
            mLogin = login;
            mPassword = password;
        }

        @Override
        protected Boolean doInBackground(Void... params)
        {
            /** Connect to server for authenticate account and get associated UID */
            try {
                /** Create Https connection */
                URL url = new URL(getString(R.string.auth_url));
                HttpsURLConnection conn = (HttpsURLConnection)url.openConnection();

                /** Use this Basic authentication */
                String userpass = mLogin + ":" + mPassword;
                String basicAuth = "Basic " + Base64.encodeToString(userpass.getBytes(), Base64.DEFAULT);
                conn.setRequestProperty("Authorization", basicAuth);

                /** Connect and get response */
                conn.connect();

                /** We don`t need to read anything if bad status */
                InputStreamReader isr;
                if ( conn.getResponseCode() < HttpURLConnection.HTTP_BAD_REQUEST )
                     isr = new InputStreamReader(conn.getInputStream());
                else {
                    conn.disconnect();
                    return false;
                }

                /** Get JSON response */
                String inputLine;
                BufferedReader in = new BufferedReader(isr);
                while ( (inputLine = in.readLine()) != null )
                    mResult += inputLine;

                in.close();
                conn.disconnect();

            } /** The date in the certificate is invalid or has expired */
            catch ( SSLHandshakeException e ) {
                /** Check if login - correct UID/not email */
                try {
                    Integer.parseInt(mLogin);
                }
                catch (NumberFormatException nfe) {
                    runOnUiThread(new Runnable(){

                        @Override
                        public void run(){
                            Toast.makeText(getApplicationContext(), getString(R.string.text_ca_error), Toast.LENGTH_SHORT).show();
                        }
                    });
                    return false;
                }

                /** If ULogin is UID - save uid/pwd without cheking */
                mEditor.putBoolean(getString(R.string.prefs_signed), mSigned = true);
                mEditor.putString(getString(R.string.prefs_uid), mLogin);
                mEditor.putString(getString(R.string.prefs_pwd), mPassword);
                mEditor.commit();
                finish();
                return false;

            } /** Over exceptions */
            catch ( Exception e ) {
                ((NoxBitApplication) getApplication()).trackException(e, true);
                e.printStackTrace();
                return false;
            }
            return true;
        }

        @Override
        protected void onPostExecute(final Boolean success)
        {
            mAuthTask = null;
            showProgress(false);

            if ( success ) {

                /** Get UID and email from response */
                try {
                    JSONObject response = new JSONObject(mResult);
                    mUid = response.getString(getString(R.string.json_uid));
                    mLogin = response.getString(getString(R.string.json_email));
                } catch (JSONException e) {
                    ((NoxBitApplication) getApplication()).trackException(e, true);
                    e.printStackTrace();
                }

                /** Save new account data in Shared Preferences and finish */
                mEditor.putBoolean(getString(R.string.prefs_signed), mSigned = true);
                mEditor.putString(getString(R.string.prefs_email), mLogin);
                mEditor.putString(getString(R.string.prefs_uid), mUid);
                mEditor.putString(getString(R.string.prefs_pwd), mPassword);
                mEditor.commit();
                finish();
            }
            else { /** Display invalid login error */
                mLoginView.requestFocus();
                mLoginView.setError(getString(R.string.error_invalid_all));
            }
        }

        @Override
        protected void onCancelled()
        {
            mAuthTask = null;
            showProgress(false);
        }
    }
}

