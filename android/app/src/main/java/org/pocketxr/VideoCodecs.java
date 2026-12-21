// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr;

import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.media.MediaFormat;
import java.util.ArrayList;
import java.util.List;

/** Shared by the console and the runtime loaded into a game. No native library initialization. */
public final class VideoCodecs {
    private VideoCodecs() {}
    // Stable IDs in stream_profiles and native/video_codec.h. Zero selects Auto.
    public static final int HEVC=1, AVC=2, AV1=4, ALL=HEVC|AVC|AV1;
    private static final class Encoder {
        final String name;
        final int codec, instances;
        final MediaCodecInfo.VideoCapabilities video;
        Encoder(String name,int codec,MediaCodecInfo.CodecCapabilities caps) {
            this.name=name;
            this.codec=codec;
            instances=caps.getMaxSupportedInstances();
            video=caps.getVideoCapabilities();
        }
    }
    private static List<Encoder> enumerate() {
        List<Encoder> encoders=new ArrayList<>();
        for(MediaCodecInfo info:new MediaCodecList(MediaCodecList.REGULAR_CODECS).getCodecInfos()) {
            if(!info.isEncoder() || info.isAlias() || !info.isHardwareAccelerated() || info.isSoftwareOnly()) continue;
            for(String mime:info.getSupportedTypes()) {
                int codec;
                switch(mime) {
                    case MediaFormat.MIMETYPE_VIDEO_HEVC: codec=HEVC; break;
                    case MediaFormat.MIMETYPE_VIDEO_AVC: codec=AVC; break;
                    case MediaFormat.MIMETYPE_VIDEO_AV1: codec=AV1; break;
                    default: continue;
                }
                try {
                    MediaCodecInfo.CodecCapabilities caps=info.getCapabilitiesForType(mime);
                    if(!caps.getEncoderCapabilities().isBitrateModeSupported(MediaCodecInfo.EncoderCapabilities.BITRATE_MODE_CBR)) continue;
                    for(int color:caps.colorFormats) if(color==MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface) {
                        encoders.add(new Encoder(info.getName(),codec,caps));
                        break;
                    }
                } catch(RuntimeException ignored) { /* Ignore broken vendor entries individually. */ }
            }
        }
        return encoders;
    }
    private static final List<Encoder> ENCODERS=enumerate();

    // The headset can run faster than the game. Check dimensions, not panel Hz as input FPS.
    public static String[] find(int width,int height,boolean packed) {
        String[] names=new String[ALL+1];
        for(Encoder encoder:ENCODERS) {
            if(names[encoder.codec]!=null || (!packed && encoder.instances<2)) continue;
            if(encoder.video.isSizeSupported(width,height)) names[encoder.codec]=encoder.name;
        }
        return names;
    }
    static int available(int width,int height,boolean packed,int decoders) {
        String[] names=find(width,height,packed);
        int mask=0;
        for(int id=1;id<names.length;id<<=1) if(names[id]!=null) mask|=id;
        return mask & decoders;
    }
}
