// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr.fixture;

import android.content.ContentProvider;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.content.ContextWrapper;
import android.content.res.Configuration;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.Locale;
import org.json.JSONArray;
import org.json.JSONObject;

/** In-memory replies used only inside the disposable test APK. No exported provider. */
final class OfflineBroker extends ContentProvider {
    private int prepares, reads, catalogs, reused;
    volatile String revision="first";
    volatile boolean unmounted;
    volatile int assetError;
    File obb;
    Context context(Context base) throws IOException {
        ContentResolver resolver=ContentResolver.wrap(this);
        obb=new File(base.getCacheDir(),"test-obb");
        Probe.check(obb.isDirectory() || obb.mkdir(),"test OBB directory");
        try(FileOutputStream out=new FileOutputStream(new File(obb,"zh.pak"))) {
            out.write(new byte[]{1,2,3});
        }
        Configuration config=new Configuration();
        config.setLocale(Locale.forLanguageTag("zh-Hans-CN"));
        return new ContextWrapper(base.createConfigurationContext(config)) {
            @Override public Context getApplicationContext() { return this; }
            @Override public ContentResolver getContentResolver() { return resolver; }
            @Override public File getObbDir() { return unmounted ? null : obb; }
            @Override public File getExternalFilesDir(String type) {
                return unmounted ? null : super.getExternalFilesDir(type);
            }
        };
    }
    synchronized void verify() {
        Probe.check(prepares==1 && reads==5,"unexpected service calls "+prepares+"/"+reads);
        Probe.check(catalogs==2 && reused>=6,"unexpected catalog reuse "+catalogs+"/"+reused);
    }
    private String response(JSONObject query) throws Exception {
        Probe.check("1234567890".equals(query.getString("app_id")),"test app identity");
        String op=query.getString("operation");
        if (op.equals("prepare")) {
            prepares++;
            return "{\"error\":0}";
        }
        if (op.equals("assets")) {
            int offset=query.getInt("offset");
            Probe.check((offset==0 && query.length()==4) || (offset==1 && query.length()==3),"catalog request");
            if(assetError!=0) return new JSONObject().put("error",assetError).toString();
            if(revision.equals(query.optString("known"))) {
                reused++;
                return new JSONObject().put("error",0).put("revision",revision).put("unchanged",true).toString();
            }
            if(offset==0) catalogs++;
            JSONObject row=new JSONObject().put("id",offset==0?"123456":"9999999999999999999")
                .put("name",offset==0?"missing.pak":"zh.pak").put("size",3)
                .put("type",offset==0?"default":"language_pack").put("metadata","资源😀")
                .put("tag",offset==0?"":"zh").put("english","Chinese").put("native","中文");
            return new JSONObject().put("error",0).put("revision",revision).put("offset",offset).put("total",2)
                .put("files",new JSONArray().put(row)).toString();
        }
        Probe.check(op.equals("read"),"unexpected operation");
        reads++;
        JSONArray args=query.getJSONArray("args");
        String model;
        switch (query.getString("method")) {
            case "ovr_User_GetLoggedInUserFriends":
                Probe.check(args.length()==0,"friend arguments");
                model="[\"UserArray\",{\"NextUrl\":[7,\"px-test\"]},[[\"User\",{\"ID\":[0,77],\"DisplayName\":[7,\"朋友😀\"]},[]]]]";
                break;
            case "ovr_User_GetNextUserArrayPage":
                Probe.check(args.toString().equals("[[\"px-test\",\"\"]]"),"page snapshot");
                model="[\"UserArray\",{},[]]";
                break;
            case "ovr_Achievements_GetAllProgress":
                model="[\"AchievementProgressArray\",{},[[\"AchievementProgress\",{\"Count\":[0,17]},[]]]]";
                break;
            case "ovr_IAP_GetProductsBySKU":
                Probe.check(args.toString().equals("[[\"A\",\"B\"],2]"),"sparse SKU list");
                model="[\"ProductArray\",{},[]]";
                break;
            case "ovr_Leaderboard_GetEntries":
                Probe.check(args.toString().equals("[\"board\",5,0,1]"),"leaderboard arguments");
                return "{\"error\":-20003,\"sdk_error\":12074,\"http_status\":400}";
            default: throw new AssertionError("unexpected read");
        }
        return "{\"error\":0,\"model\":"+model+"}";
    }
    @Override public synchronized Bundle call(String authority,String method,String arg,Bundle extras) {
        Probe.check("org.pocketxr.platform".equals(authority) && "sdk".equals(method),"request destination");
        try {
            Bundle reply=new Bundle();
            reply.putString("reply",response(new JSONObject(extras.getString("request"))));
            return reply;
        } catch (Exception failure) { throw new AssertionError(failure); }
    }
    @Override public boolean onCreate() { return true; }
    @Override public Cursor query(Uri uri,String[] columns,String where,String[] args,String order) { throw new AssertionError(); }
    @Override public String getType(Uri uri) { throw new AssertionError(); }
    @Override public Uri insert(Uri uri,ContentValues values) { throw new AssertionError(); }
    @Override public int delete(Uri uri,String where,String[] args) { throw new AssertionError(); }
    @Override public int update(Uri uri,ContentValues values,String where,String[] args) { throw new AssertionError(); }
}
