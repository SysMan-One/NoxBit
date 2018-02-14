package com.noxbit.noxbitengine;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.os.Environment;
import android.support.v7.app.AppCompatActivity;
import android.view.View;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.ListView;
import android.widget.AdapterView.OnItemClickListener;
import android.widget.TextView;

import java.io.File;
import java.util.ArrayList;

public class BrowseActivity extends AppCompatActivity 
{
    /** UI references */
    ListView mDirList;
    TextView mPathViev;

    ArrayList<String> mDirArray = new ArrayList<>();
    ArrayAdapter<String> mAdapter;

    String mPath = "/";
    int mSelectedId = -1;

    @Override
    protected void onCreate(Bundle savedInstanceState)
    {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_browse);

        mPathViev = (TextView) findViewById(R.id.textView);
        mDirList = (ListView) findViewById(R.id.dirList);
        mAdapter = new ArrayAdapter<>(this, android.R.layout.simple_list_item_1, mDirArray);
        mDirList.setAdapter(mAdapter);
        mDirList.setOnItemClickListener(new OnItemClickListener()
        {
            public void onItemClick(AdapterView<?> parent, View view, int position, long id)
            {
                mSelectedId = (int)id;
                updateDirList();
            }
        });

        /** Get current cache path if it was choosed earlier*/
        Bundle bundle = getIntent().getExtras();
        if ( bundle != null )
            mPath = (bundle.getString(getString(R.string.param_path), Environment.getExternalStorageDirectory().getAbsolutePath()));

        mPathViev.setText(mPath);
        updateDirList();
    }

    public void onClickCancel(View view)
    {
        finish();
    }

    public void onClickSubmit(View view)
    {
        Intent intent = new Intent();
        intent.putExtra(getString(R.string.param_path), mPath);
        setResult(Activity.RESULT_OK, intent);
        finish();
    }

    private void updateDirList()
    {
      //  if ( (mSelectedId == 0) && mPath.equals("/") )
      //      return;

        if ( (mSelectedId == 0) && mPath.equals(Environment.getExternalStorageDirectory().getAbsolutePath()) )
            return;

        if ( mSelectedId == 0 )
            mPath = mPath.substring(0, mPath.lastIndexOf("/"));
        else if ( mSelectedId != -1 )
            mPath = mPath + "/" + mDirArray.get(mSelectedId);

        mSelectedId = -1;
        File[] files = new File(mPath).listFiles();
        mDirArray.clear();
        for (File aFile : files)
        {
            if ( aFile.isDirectory() && dir_opened(aFile.getPath()) )
                    mDirArray.add(aFile.getName());
        }

        mDirArray.add(0, "..");

        mAdapter.notifyDataSetChanged();
        mPathViev.setText(mPath);
    }

    private boolean dir_opened(String url)
    {
        try
        {
            File[] files = new File(url).listFiles();
            for (@SuppressWarnings("unused") File aFile : files);
            return true;
        }
        catch (Exception e)
        {
            return false;
        }
    }
}