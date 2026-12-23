package org.pocketxr;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.Bundle;
import android.net.InetAddresses;
import java.util.Locale;

final class StreamProfiles {
    static { System.loadLibrary("pocketxr_probe"); }
    static final int MIN_SCALE=50, MAX_SCALE=250;
    static native int videoScale(int width,int height,int scale,int hz);
    static int backendId(Context context, String name) {
        switch(name.toLowerCase(Locale.ROOT)) {
            case "pocketxr": return 4;
            case "auto": return 3;
            default: throw new IllegalArgumentException(context.getString(R.string.protocol_error));
        }
    }
    // Deliberately outside the Android package namespace.
    static final String GLOBAL="@picture";
    private static final String[] PICTURE={"render_scale_percent","stream_scale_percent","auto_stream","headset_scaling",
        "refresh_hz","total_bitrate_mbps","phone_preview","encoder_backend",
        "game_foveation","auto_bitrate","bitrate_cap_mbps","bitrate_goal_mbps"};
    static int streamLimit(int manual,boolean automatic,boolean headset) {
        return headset ? MAX_SCALE : automatic ? 100 : manual;
    }
    static boolean isPictureKey(String key) {
        for(String item:PICTURE) if(item.equals(key)) return true;
        return false;
    }
    static boolean follows(SharedPreferences prefs,String game) {
        if(GLOBAL.equals(game)) return false;
        for(String key:PICTURE) if(prefs.contains(game+":"+key)) return false;
        return true;
    }
    static int bitrate(Context context,String game) {
        SharedPreferences prefs=context.getSharedPreferences("stream_profiles",Context.MODE_PRIVATE);
        return prefs.getInt(game+":total_bitrate_mbps",prefs.getInt(GLOBAL+":total_bitrate_mbps",30));
    }
    static int preview(Context context,String game) {
        SharedPreferences prefs=context.getSharedPreferences("stream_profiles",Context.MODE_PRIVATE);
        // Older independent profiles predate preview. Do not enable it on an
        // upgrade merely because the player changes the global default.
        return prefs.getInt(game+":phone_preview",follows(prefs,game)?prefs.getInt(GLOBAL+":phone_preview",0):0);
    }
    static Bundle read(Context context,String game) {
        SharedPreferences prefs=context.getSharedPreferences("stream_profiles",Context.MODE_PRIVATE);
        Bundle result=new Bundle();
        result.putBoolean("follow_picture",follows(prefs,game));
        int scale=prefs.getInt(game+":render_scale_percent",prefs.getInt(GLOBAL+":render_scale_percent",75));
        String picture=result.getBoolean("follow_picture") ? GLOBAL : game;
        int stream=prefs.getInt(picture+":stream_scale_percent",100);
        int automatic=prefs.getInt(picture+":auto_stream",1);
        int headset=prefs.getInt(picture+":headset_scaling",0);
        int limit=streamLimit(stream,automatic==1,headset==1);
        int width=prefs.getInt(game+":reference_width",2064),height=prefs.getInt(game+":reference_height",2208);
        result.putInt("render_scale_percent",scale);
        result.putInt("stream_scale_percent",stream);
        result.putInt("auto_stream",automatic);
        result.putInt("headset_scaling",headset);
        result.putInt("game_foveation",prefs.getInt(picture+":game_foveation",0));
        result.putInt("auto_bitrate",prefs.getInt(picture+":auto_bitrate",0));
        result.putInt("bitrate_cap_mbps",prefs.getInt(picture+":bitrate_cap_mbps",200));
        result.putInt("bitrate_goal_mbps",Math.min(result.getInt("bitrate_cap_mbps"),prefs.getInt(picture+":bitrate_goal_mbps",100)));
        // Runtime applies the limit to the active game's startup render size.
        result.putInt("stream_limit_percent",limit);
        result.putInt("reference_width",width); result.putInt("reference_height",height);
        result.putString("headset_model",prefs.getString(game+":headset_model","Quest 3"));
        result.putString("reference_basis",prefs.getString(game+":reference_basis","native_panel"));
        int hz=prefs.getInt(game+":refresh_hz",prefs.getInt(GLOBAL+":refresh_hz",72));
        int video=videoScale(width,height,Math.min(scale,limit),hz);
        result.putInt("render_width",pixels(width,scale)); result.putInt("render_height",pixels(height,scale));
        result.putInt("eye_width",pixels(width,video)); result.putInt("eye_height",pixels(height,video));
        result.putInt("refresh_hz",hz);
        result.putInt("total_bitrate_mbps",bitrate(context,game));
        result.putInt("phone_preview",preview(context,game));
        // The phone's game frame limiter can also pace MediaCodec windows.
        if ("com.vrchat.oculus.quest".equals(game) && "OnePlus".equalsIgnoreCase(android.os.Build.MANUFACTURER))
            result.putInt("surface_producer",1);
        // A legacy Auto or fixed backend is not consent to third-party connections.
        result.putInt("backend_id",prefs.getBoolean(game+":compatibility",false) ? 3 : 4);
        result.putInt("video_codec",prefs.getInt(game+":video_codec",0));
        result.putInt("encoder_backend",prefs.getInt(game+":encoder_backend",result.getBoolean("follow_picture")
            ? prefs.getInt(GLOBAL+":encoder_backend",0) : 0));
        result.putInt("wivrn_decoders",prefs.getInt(game+":wivrn_decoders",0));
        result.putString("headset_address",prefs.getString(game+":headset_address",""));
        result.putInt("video_queue",prefs.getInt(game+":video_queue",2));
        result.putInt("keyframe_seconds",prefs.getInt(game+":keyframe_seconds",1));
        result.putInt("haptic_percent",prefs.getInt(game+":haptic_percent",100));
        result.putInt("stick_deadzone",prefs.getInt(game+":stick_deadzone",0));
        result.putInt("grip_offset_mm",prefs.getInt(game+":grip_offset_mm",0));
        result.putInt("game_audio",prefs.getInt(game+":game_audio",1));
        result.putInt("headset_mic",prefs.getInt(game+":headset_mic",1));
        result.putInt("transport_tcp",prefs.getInt(game+":transport_tcp",0));
        return result;
    }
    static void save(Context context,String game,Bundle value) {
        int scale=value.getInt("render_scale_percent");
        int hz=value.getInt("refresh_hz"),bitrate=value.getInt("total_bitrate_mbps");
        if(game==null || (!GLOBAL.equals(game) && !game.matches("[a-zA-Z0-9_]+(\\.[a-zA-Z0-9_]+)+")) || game.length()>255)
            throw new IllegalArgumentException(context.getString(R.string.package_error));
        if(scale<MIN_SCALE || scale>MAX_SCALE)
            throw new IllegalArgumentException(context.getString(R.string.scale_error,MIN_SCALE,MAX_SCALE));
        if(hz!=72 && hz!=80 && hz!=90 && hz!=120)
            throw new IllegalArgumentException(context.getString(R.string.refresh_error));
        if(bitrate<10 || bitrate>200) throw new IllegalArgumentException(context.getString(R.string.bitrate_error));
        Bundle previous=read(context,game);
        int stream=value.getInt("stream_scale_percent",previous.getInt("stream_scale_percent"));
        if(stream<MIN_SCALE || stream>MAX_SCALE)
            throw new IllegalArgumentException(context.getString(R.string.scale_error,MIN_SCALE,MAX_SCALE));
        int preview=value.getInt("phone_preview",previous.getInt("phone_preview"));
        if(preview<0 || preview>2) throw new IllegalArgumentException(context.getString(R.string.preview_error));
        int width=previous.getInt("reference_width"),height=previous.getInt("reference_height");
        int automatic=value.getInt("auto_stream",previous.getInt("auto_stream"));
        int headset=value.getInt("headset_scaling",previous.getInt("headset_scaling"));
        int autoRate=value.getInt("auto_bitrate",previous.getInt("auto_bitrate"));
        int goal=value.getInt("bitrate_goal_mbps",previous.getInt("bitrate_goal_mbps"));
        int cap=value.getInt("bitrate_cap_mbps",previous.getInt("bitrate_cap_mbps"));
        if((autoRate&~1)!=0 || goal<10 || goal>cap || cap>200) throw new IllegalArgumentException(context.getString(R.string.bitrate_error));
        int gameFocus=value.getInt("game_foveation",previous.getInt("game_foveation"));
        if(gameFocus<0 || gameFocus>4)
            throw new IllegalArgumentException(context.getString(R.string.input_error));
        if(((automatic|headset)&~1)!=0) throw new IllegalArgumentException(context.getString(R.string.input_error));
        int limit=streamLimit(stream,automatic==1,headset==1);
        if(videoScale(width,height,scale,hz)==0 || videoScale(width,height,Math.min(scale,limit),hz)==0)
            throw new IllegalArgumentException(context.getString(R.string.resolution_error));
        int queue=value.getInt("video_queue",previous.getInt("video_queue"));
        int keyframe=value.getInt("keyframe_seconds",previous.getInt("keyframe_seconds"));
        int haptic=value.getInt("haptic_percent",previous.getInt("haptic_percent"));
        int deadzone=value.getInt("stick_deadzone",previous.getInt("stick_deadzone"));
        int gripOffset=value.getInt("grip_offset_mm",previous.getInt("grip_offset_mm"));
        int sound=value.getInt("game_audio",previous.getInt("game_audio"));
        int mic=value.getInt("headset_mic",previous.getInt("headset_mic"));
        int tcp=value.getInt("transport_tcp",previous.getInt("transport_tcp"));
        if(queue<1 || queue>4 || keyframe<1 || keyframe>5 || haptic<0 || haptic>100 ||
                deadzone<0 || deadzone>30 || gripOffset < -100 || gripOffset > 100 || ((sound|mic|tcp)&~1)!=0)
            throw new IllegalArgumentException(context.getString(R.string.input_error));
        int backend=value.getInt("backend_id",previous.getInt("backend_id",4));
        int codec=value.getInt("video_codec",previous.getInt("video_codec"));
        int encoder=value.getInt("encoder_backend",previous.getInt("encoder_backend",0));
        if(codec!=0 && codec!=VideoCodecs.HEVC && codec!=VideoCodecs.AVC && codec!=VideoCodecs.AV1)
            throw new IllegalArgumentException(context.getString(R.string.input_error));
        if(encoder<0 || encoder>2) throw new IllegalArgumentException(context.getString(R.string.input_error));
        String address=value.getString("headset_address",previous.getString("headset_address","")).trim();
        if(backend!=3 && backend!=4) throw new IllegalArgumentException(context.getString(R.string.backend_error));
        if(!address.isEmpty() && (address.contains(":") || !InetAddresses.isNumericAddress(address)))
            throw new IllegalArgumentException(context.getString(R.string.address_error));
        SharedPreferences.Editor editor=context.getSharedPreferences("stream_profiles",Context.MODE_PRIVATE).edit();
        boolean inherit=!GLOBAL.equals(game) && value.getBoolean("follow_picture",false);
        for(String key:PICTURE) {
            if(inherit) editor.remove(game+":"+key);
            else editor.putInt(game+":"+key,value.getInt(key,previous.getInt(key)));
        }
        if(!GLOBAL.equals(game)) {
            editor.putInt(game+":video_queue",queue).putInt(game+":keyframe_seconds",keyframe)
                .putInt(game+":haptic_percent",haptic).putInt(game+":stick_deadzone",deadzone)
                .putInt(game+":grip_offset_mm",gripOffset)
                .putInt(game+":game_audio",sound).putInt(game+":headset_mic",mic)
                .putInt(game+":transport_tcp",tcp)
                .putInt(game+":video_codec",codec)
                .putBoolean(game+":compatibility",backend==3).putString(game+":headset_address",address);
        }
        if(!editor.commit())
            throw new IllegalStateException(context.getString(R.string.save_failed));
    }
    static int pixels(int base,int scale) { return ((int)Math.round(base*scale/100.0)+1)&~1; }
    static void headset(Context context,String game,Bundle value) {
        int width=value.getInt("reference_width"),height=value.getInt("reference_height");
        String model=value.getString("headset_model","");
        String basis=value.getString("reference_basis","client_reported");
        if(width<640 || width>4096 || height<640 || height>4096 || model.length()>255)
            throw new IllegalArgumentException("Invalid headset geometry");
        if(!"native_panel".equals(basis) && !"client_reported".equals(basis))
            throw new IllegalArgumentException("Invalid resolution basis");
        SharedPreferences prefs=context.getSharedPreferences("stream_profiles",Context.MODE_PRIVATE);
        SharedPreferences.Editor editor=prefs.edit();
        if(value.containsKey("wivrn_decoders"))
            editor.putInt(game+":wivrn_decoders",value.getInt("wivrn_decoders") & VideoCodecs.ALL);
        else if(!model.equals(prefs.getString(game+":headset_model","")))
            editor.remove(game+":wivrn_decoders");
        editor
            .putInt(game+":reference_width",width).putInt(game+":reference_height",height)
            .putString(game+":headset_model",model).putString(game+":reference_basis",basis).apply();
    }
}
