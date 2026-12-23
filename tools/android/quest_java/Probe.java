// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr.fixture;

import android.app.Activity;
import android.app.Instrumentation;
import android.content.Context;
import android.os.Bundle;
import java.io.File;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import org.json.JSONObject;

/** Standalone test client. No PocketXR or Meta classes on its compile class path. */
public class Probe extends Instrumentation {
    private static native int startXR(Context context);
    private static native int startSDK(Context context);
    private static native void earlyLocale();
    private static native void verifyNativeReads();
    private String mode;
    @Override public void onCreate(Bundle args) {
        mode=args.getString("mode", "xr");
        start();
    }
    static void check(boolean value, String message) {
        if (!value) throw new AssertionError(message);
    }
    static int version(String name, String method) throws Exception {
        return (Integer)Class.forName(name).getMethod(method).invoke(null);
    }
    private void verify() throws Exception {
        Context app = getTargetContext().getApplicationContext();
        System.loadLibrary("probe");
        try {
            Class.forName("metavr.os.Build");
            throw new AssertionError("Unexpected preinstalled class");
        } catch (ClassNotFoundException absent) {}
        if (mode.equals("sdk")) {
            int result = startSDK(app);
            check(result < 0 && result > -100, "unregistered SDK result="+result);
        } else {
            int result = startXR(app);
            check(result==0,"OpenXR loader result="+result);
        }
        int sdk = version("metavr.os.Build$Version", "getApiVersion");
        check(sdk >= 207 && sdk == version("horizonos.os.Build$HorizonOsSdk", "getVersion") &&
              sdk == version("horizonos.os.Build$Version", "getApiVersion"), "version aliases");
        check(version("vros.os.VrosBuild", "getSdkVersion")==17, "overwrote app class");
        Class<?> event = Class.forName("com.oculus.os.AnalyticsEvent");
        Class<?> log = Class.forName("com.oculus.os.UnifiedTelemetryLogger");
        Object instance = log.getMethod("getInstance",Context.class).invoke(null,app);
        log.getMethod("reportEvent",event,boolean.class).invoke(instance,event.getConstructor(String.class).newInstance("test"),true);
        Class.forName("org.venture_emu.game.LegacyInput").getMethod("post",Context.class,int[].class).invoke(null,app,new int[0]);
        String prefix="horizonos.supplement.hzplatformclientcore.";
        Class<?> config=Class.forName(prefix+"AndroidHorizonPlatformConfig");
        Class<?> core=Class.forName(prefix+"HorizonPlatformCore");
        Object client=core.getConstructor().newInstance();
        OfflineBroker offline=mode.equals("reads") ? new OfflineBroker() : null;
        Object settings=config.getConstructor(Context.class,String.class).newInstance(
            offline==null ? app : offline.context(app),"1234567890");
        if (offline!=null) {
            earlyLocale();
            core.getMethod("setup",config).invoke(client,settings);
            verifyReads(app,client,core,offline);
            verifyAssets(client,core,offline);
            offline.verify();
            return;
        }
        try {
            core.getMethod("setup",config).invoke(client,settings);
            throw new AssertionError("no account binding");
        } catch(InvocationTargetException ex) {
            if (!(ex.getCause() instanceof IllegalStateException)) throw ex;
        }
        long session=(Long)core.getMethod("getGlobalSessionId").invoke(client);
        Method count=core.getMethod("getMessageCount",long.class);
        Method pop=core.getMethod("popMessage",long.class,boolean.class);
        Method request=core.getMethod("makeRequest",String.class,String.class,int.class,String.class,int.class);
        long id=(Long)request.invoke(client,"entitlements","get_is_viewer_entitled",1,"{}",37);
        check(id!=0 && (Integer)count.invoke(client,session)==1,"one completion");
        Object reply=pop.invoke(client,session,false);
        check(reply.getClass().getField("requestId").getLong(reply)==id &&
              reply.getClass().getField("cookie").getInt(reply)==37 &&
              reply.getClass().getField("statusCode").getInt(reply)==-20007,"denied without initialization");
        check(pop.invoke(client,session,false)==null,"duplicate completion");
        long sub=(Long)core.getMethod("makeSession",String.class,String.class,int.class,String.class,int.class)
            .invoke(client,"users","test",1,"{}",38);
        check(sub!=session,"separate subscription");
        core.getMethod("stopSession",long.class).invoke(client,sub);
        check(startXR(app)==0 && Class.forName(prefix+"HorizonPlatformCore")==core,"repeat init");
        for (File file : app.getCodeCacheDir().listFiles()) check(!file.getName().startsWith("pxr-"),"left a dex file");
    }
    private static JSONObject query(Object client,Class<?> core,String module,String method,
                                    String args,int expected) throws Exception {
        Method request=core.getMethod("makeRequest",String.class,String.class,int.class,String.class,int.class);
        Method pop=core.getMethod("popMessage",long.class,boolean.class);
        long session=(Long)core.getMethod("getGlobalSessionId").invoke(client);
        long id=(Long)request.invoke(client,module,method,1,args,91);
        for(int i=0;i<500;i++) {
            Object reply=pop.invoke(client,session,false);
            if(reply==null) { Thread.sleep(4); continue; }
            int status=reply.getClass().getField("statusCode").getInt(reply);
            check(id!=0 && reply.getClass().getField("requestId").getLong(reply)==id &&
                  status==expected && pop.invoke(client,session,false)==null,method+" status="+status);
            JSONObject data=new JSONObject((String)reply.getClass().getField("data").get(reply));
            check(expected==0 || data.length()==0,"data returned on failure");
            return data;
        }
        throw new AssertionError("missing reply for "+method);
    }
    private static void verifyAssets(Object client,Class<?> core,OfflineBroker offline) throws Exception {
        JSONObject launch=query(client,core,"application_lifecycle","get_launch_details","{}",0);
        check(launch.getInt("launch_type")==1 && launch.getString("launch_source").equals("library") &&
              launch.getString("deeplink_message").isEmpty(),"ordinary launch");
        query(client,core,"asset_file","get_list","{}",-20003);
        offline.unmounted=false;
        offline.revision="second";
        org.json.JSONArray files=query(client,core,"asset_file","get_list","{}",0).getJSONArray("data");
        check(files.length()==2 && files.getJSONObject(0).getString("download_status").equals("available"),"missing file");
        check(query(client,core,"asset_file","status","{\"asset_file_id\":123456}",0)
              .getString("filepath").equals(new File(offline.obb,"missing.pak").getAbsolutePath()),"legacy asset status");
        File local=new File(offline.obb,"zh.pak");
        JSONObject language=query(client,core,"language_pack","get_current","{}",0);
        check(language.getString("filepath").equals(local.getAbsolutePath()) &&
              language.getJSONObject("language").getString("native_name").equals("中文") &&
              language.getString("metadata").equals("资源😀"),"language pack");
        String byName="{\"asset_file_name\":\"zh.pak\"}";
        check(query(client,core,"asset_file","status_by_name",byName,0)
              .getString("download_status").equals("installed"),"installed resource");
        query(client,core,"asset_file","status_by_name","{\"asset_file_name\":\"../zh.pak\"}",-20002);
        try(java.io.RandomAccessFile file=new java.io.RandomAccessFile(local,"rw")) { file.setLength(1); }
        check(query(client,core,"asset_file","status_by_id","{\"asset_file_id\":\"9999999999999999999\"}",0)
              .getString("download_status").equals("available"),"truncated resource");
        query(client,core,"language_pack","get_current","{}",-20003);
        for(int error:new int[]{-20001,-20002,-20008}) {
            offline.assetError=error;
            query(client,core,"asset_file","get_list","{}",error);
        }
    }
    private static void verifyReads(Context app,Object client,Class<?> core,OfflineBroker offline) throws Exception {
        long session=(Long)core.getMethod("getGlobalSessionId").invoke(client);
        Method request=core.getMethod("makeRequest",String.class,String.class,int.class,String.class,int.class);
        Method pop=core.getMethod("popMessage",long.class,boolean.class);
        String[][] requests={{"users","get_logged_in_user_friends"},{"users","get_next_user_array_page"},
            {"application","get_version"},{"cloud_storage2","get_user_directory_path"},
            {"cloud_storage2","get_user_directory_path"}};
        String args="{}";
        for (int i=0;i<requests.length;++i) {
            long id=(Long)request.invoke(client,requests[i][0],requests[i][1],1,args,70+i);
            if (i==0) verifyNativeReads(); // leave the Java completion pending during native polling
            Object reply=null;
            for (int wait=0;wait<500 && reply==null;++wait) {
                reply=pop.invoke(client,session,false);
                if (reply==null) Thread.sleep(4);
            }
            check(reply!=null && id!=0 && reply.getClass().getField("requestId").getLong(reply)==id &&
                  reply.getClass().getField("cookie").getInt(reply)==70+i,"completion "+i);
            int status=reply.getClass().getField("statusCode").getInt(reply);
            check(status==(offline.unmounted ? -20003 : 0),"Horizon request "+i+" failed "+status);
            String raw=(String)reply.getClass().getField("data").get(reply);
            args="{}";
            if (i==0) {
                JSONObject friends=new JSONObject(raw);
                check(friends.getJSONArray("data").getJSONObject(0).getString("display_name").equals("朋友😀"),"Unicode");
                args=new JSONObject().put("handle",friends).toString();
            } else if (i==1) check(new JSONObject(raw).getJSONArray("data").length()==0,"last page");
            else if (i==2) {
                JSONObject version=new JSONObject(raw);
                check(version.getLong("current_code")==42 && version.getString("current_name").equals("Fixture-测试") &&
                      !version.has("latest_code"),"installed version");
            } else if (offline.unmounted) {
                check(raw.equals("{}"),"unexpected path without storage");
            } else {
                File path=new File(app.getExternalFilesDir(null),"cloud/data");
                check(path.isDirectory() && path.getAbsolutePath().equals(new org.json.JSONTokener(raw).nextValue()),"local cloud path");
                offline.unmounted=true;
            }
            check(pop.invoke(client,session,false)==null,"duplicate reply");
        }
    }
    @Override public void onStart() {
        Bundle result = new Bundle();
        try {
            verify();
            result.putString("stream",mode+" Java compatibility passed");
            finish(Activity.RESULT_OK,result);
        } catch(Throwable failure) {
            result.putString("stream",android.util.Log.getStackTraceString(failure));
            finish(Activity.RESULT_CANCELED,result);
        }
    }
}
