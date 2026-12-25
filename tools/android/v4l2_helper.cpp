// SPDX-License-Identifier: GPL-3.0-or-later
// Qualcomm msm_vidc encoder. The only IPC endpoint is an inherited socket.
#include "v4l2_channel.h"
#include <linux/dma-buf.h>
#include <linux/dma-heap.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <poll.h>
#include <fcntl.h>
#include <array>
#include <chrono>
#include <cstring>
#include <string>
#include <system_error>

namespace {
using namespace pocketxr::v4l2;
constexpr int channel=STDIN_FILENO;
constexpr auto input=V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, capture=V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
int64_t timestamp() {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}
void check(int rc,const char *op) {
    if(rc<0) throw std::system_error(errno,std::generic_category(),op);
}
void control(int fd,unsigned long request,void *arg,const char *op) {
    check(TEMP_FAILURE_RETRY(ioctl(fd,request,arg)),op);
}
struct Buffer {
    Fd fd;
    uint32_t size=0;
    void *address=MAP_FAILED;
    ~Buffer() { if(address!=MAP_FAILED) munmap(address,size); }
    void allocate(int heap,uint32_t bytes) {
        dma_heap_allocation_data a{};
        a.len=bytes; a.fd_flags=O_RDWR|O_CLOEXEC;
        control(heap,DMA_HEAP_IOCTL_ALLOC,&a,"DMA_HEAP_IOCTL_ALLOC");
        fd.value=a.fd; size=bytes;
        address=mmap(nullptr,size,PROT_READ,MAP_SHARED,fd.value,0);
        if(address==MAP_FAILED) check(-1,"capture mmap");
    }
    void sync(uint64_t flags) {
        dma_buf_sync s{flags|DMA_BUF_SYNC_READ};
        control(fd.value,DMA_BUF_IOCTL_SYNC,&s,"DMA_BUF_IOCTL_SYNC");
    }
    void import(uint32_t bytes) {
        // AHardwareBuffer_sendHandleToUnixSocket can also supply small gralloc
        // metadata descriptors. Keep only a DMA-BUF large enough for NV12.
        char payload[8192];
        alignas(cmsghdr) char ancillary[CMSG_SPACE(16*sizeof(int))]{};
        iovec iov{payload,sizeof(payload)};
        msghdr msg{};
        msg.msg_iov=&iov; msg.msg_iovlen=1;
        msg.msg_control=ancillary; msg.msg_controllen=sizeof(ancillary);
        require(TEMP_FAILURE_RETRY(recvmsg(channel,&msg,MSG_CMSG_CLOEXEC))>0,"Missing GPU buffer");
        for(auto *c=CMSG_FIRSTHDR(&msg);c;c=CMSG_NXTHDR(&msg,c)) {
            if(c->cmsg_level!=SOL_SOCKET || c->cmsg_type!=SCM_RIGHTS) continue;
            auto *fds=reinterpret_cast<int *>(CMSG_DATA(c));
            for(size_t i=0;i<(c->cmsg_len-CMSG_LEN(0))/sizeof(int);++i) {
                if(fd.value<0 && lseek(fds[i],0,SEEK_END)>=bytes) {
                    fd.value=fds[i]; size=bytes;
                    lseek(fd.value,0,SEEK_SET);
                } else close(fds[i]);
            }
        }
        require(!(msg.msg_flags&(MSG_CTRUNC|MSG_TRUNC)) && fd.value>=0,"Invalid NV12 DMA-BUF");
        sync(DMA_BUF_SYNC_START); sync(DMA_BUF_SYNC_END);
    }
};

class Encoder {
    Fd device;
    std::array<Buffer,slots> raw;
    std::array<Buffer,12> compressed;
    std::array<bool,slots> queued{};
    std::array<Message,slots> pending{};
    unsigned count=0,eye=0;
    bool streaming=false;
    static constexpr uint32_t priority=0x0099202au, low_latency=0x00992003u;
    ControlReport report;
    void optional(uint32_t id,const char *name,int value,ControlResult &result) {
        v4l2_queryctrl query{}; query.id=id;
        if(TEMP_FAILURE_RETRY(ioctl(fd(),VIDIOC_QUERYCTRL,&query))<0) { result.set_error=errno; return; }
        if(strncmp(reinterpret_cast<char *>(query.name),name,sizeof(query.name))) return;
        v4l2_control ctrl{id,value};
        result.set_error=TEMP_FAILURE_RETRY(ioctl(fd(),VIDIOC_S_CTRL,&ctrl))<0 ? errno : 0;
        result.get_error=0;
    }
    void readback(uint32_t id,ControlResult &result) {
        if(result.get_error) return;
        v4l2_control ctrl{id,0};
        if(TEMP_FAILURE_RETRY(ioctl(fd(),VIDIOC_G_CTRL,&ctrl))<0) result.get_error=errno;
        else result.value=ctrl.value;
    }
    void format(v4l2_buf_type type,uint32_t code,const Config &cfg) {
        v4l2_format fmt{}; fmt.type=type;
        auto &p=fmt.fmt.pix_mp;
        p.width=cfg.width; p.height=cfg.height; p.pixelformat=code; p.field=V4L2_FIELD_NONE;
        p.num_planes=1; p.colorspace=V4L2_COLORSPACE_REC709; p.ycbcr_enc=V4L2_YCBCR_ENC_709;
        p.quantization=V4L2_QUANTIZATION_LIM_RANGE; p.xfer_func=V4L2_XFER_FUNC_709;
        control(device.value,VIDIOC_S_FMT,&fmt,type==input?"S_FMT NV12":"S_FMT bitstream");
        require(p.pixelformat==code && p.num_planes==1,"Unsupported V4L2 format");
    }
    void setting(uint32_t id,int value,const char *name) {
        v4l2_control ctrl{id,value};
        control(device.value,VIDIOC_S_CTRL,&ctrl,name);
    }
    unsigned request(v4l2_buf_type type,unsigned n) {
        v4l2_requestbuffers req{};
        req.count=n; req.type=type; req.memory=V4L2_MEMORY_DMABUF;
        control(device.value,VIDIOC_REQBUFS,&req,"VIDIOC_REQBUFS DMABUF");
        require(req.count>=slots && req.count<=compressed.size(),"Unsupported V4L2 buffer count");
        return req.count;
    }
    void queue(v4l2_buf_type type,unsigned index,int64_t pts=0) {
        auto &buf=type==input?raw.at(index):compressed.at(index);
        v4l2_buffer b{}; v4l2_plane p{};
        b.type=type; b.memory=V4L2_MEMORY_DMABUF; b.index=index; b.length=1;
        b.m.planes=&p; p.m.fd=buf.fd.value; p.length=buf.size;
        p.bytesused=type==input?buf.size:0; b.field=V4L2_FIELD_NONE;
        b.timestamp.tv_sec=pts/1000000; b.timestamp.tv_usec=pts%1000000;
        control(device.value,VIDIOC_QBUF,&b,type==input?"QBUF NV12":"QBUF bitstream");
    }
public:
    Message layout{Layout};
    int fd() const { return device.value; }
    bool outstanding() const {
        return std::any_of(pending.begin(),pending.end(),[](const auto &p){return p.pts!=0;});
    }
    short events() const {
        return POLLIN | (std::any_of(queued.begin(),queued.end(),[](bool q){return q;})?POLLOUT:0);
    }
    void configure(const Config &cfg,unsigned stream) {
        eye=stream;
        device.value=open("/dev/video33",O_RDWR|O_NONBLOCK|O_CLOEXEC);
        check(fd(),"open /dev/video33");
        v4l2_capability caps{};
        control(fd(),VIDIOC_QUERYCAP,&caps,"VIDIOC_QUERYCAP");
        require(!strncmp(reinterpret_cast<char *>(caps.card),"msm_vidc_encoder",sizeof(caps.card)),"Not a Qualcomm encoder");
        format(capture,cfg.hevc?V4L2_PIX_FMT_HEVC:V4L2_PIX_FMT_H264,cfg);
        format(input,V4L2_PIX_FMT_NV12,cfg);
        for(auto type:{input,capture}) {
            v4l2_streamparm rate{}; rate.type=type; rate.parm.output.timeperframe={1,cfg.hz};
            control(fd(),VIDIOC_S_PARM,&rate,"VIDIOC_S_PARM");
        }
        setting(V4L2_CID_MPEG_VIDEO_BITRATE_MODE,V4L2_MPEG_VIDEO_BITRATE_MODE_CBR,"set CBR");
        setting(V4L2_CID_MPEG_VIDEO_BITRATE,cfg.mbps*500000,"set bitrate");
        setting(V4L2_CID_MPEG_VIDEO_B_FRAMES,0,"disable B frames");
        setting(V4L2_CID_MPEG_VIDEO_GOP_SIZE,cfg.hz*cfg.seconds-1,"set GOP");
        setting(V4L2_CID_MPEG_VIDEO_HEADER_MODE,V4L2_MPEG_VIDEO_HEADER_MODE_JOINED_WITH_1ST_FRAME,"join headers");
        setting(V4L2_CID_MPEG_VIDEO_PREPEND_SPSPPS_TO_IDR,1,"repeat headers");
        // Use optional Qualcomm controls only when the driver reports their expected names.
        optional(priority,"PRIORITY",0,report.priority);
        optional(low_latency,"LOWLATENCY_MODE",1,report.low_latency);
        v4l2_format fmt{}; fmt.type=input;
        control(fd(),VIDIOC_G_FMT,&fmt,"G_FMT NV12");
        auto &p=fmt.fmt.pix_mp;
        const uint32_t stride=p.plane_fmt[0].bytesperline,rows=(cfg.height+31)&~31u;
        const uint32_t bytes=p.plane_fmt[0].sizeimage;
        require(p.width==cfg.width && p.height==cfg.height && stride>=cfg.width && !(stride%4) &&
                uint64_t(stride)*rows*3/2<=bytes && bytes<=max_bytes,"Unsupported Qualcomm NV12 layout");
        layout={Layout,0,0,stride,rows,bytes};
        request(input,10);
        fmt={}; fmt.type=capture;
        control(fd(),VIDIOC_G_FMT,&fmt,"G_FMT bitstream");
        const auto capacity=p.plane_fmt[0].sizeimage;
        require(capacity && capacity<=max_bytes,"Invalid bitstream size");
        count=request(capture,6);
        Fd heap; heap.value=open("/dev/dma_heap/system",O_RDONLY|O_CLOEXEC);
        check(heap.value,"open system DMA heap");
        for(unsigned i=0;i<count;++i) compressed[i].allocate(heap.value,capacity);
    }
    ControlReport start() {
        for(auto &b:raw) b.import(layout.bytes);
        for(auto type:{capture,input}) control(fd(),VIDIOC_STREAMON,&type,"VIDIOC_STREAMON");
        streaming=true;
        for(unsigned i=0;i<count;++i) queue(capture,i);
        readback(priority,report.priority);
        readback(low_latency,report.low_latency);
        return report;
    }
    bool operating_rate(unsigned hz) {
        v4l2_streamparm p{}; p.type=input;
        p.parm.output.timeperframe={1,hz};
        return TEMP_FAILURE_RETRY(ioctl(fd(),VIDIOC_S_PARM,&p))==0;
    }
    bool rates_match(unsigned operating,unsigned video) {
        // Qualcomm uses OUTPUT (raw input) for throughput and CAPTURE for
        // the encoded frame rate. Never accept a change to the latter.
        for(auto type:{input,capture}) {
            v4l2_streamparm p{}; p.type=type;
            if(TEMP_FAILURE_RETRY(ioctl(fd(),VIDIOC_G_PARM,&p))<0) return false;
            auto t=type==input ? p.parm.output.timeperframe : p.parm.capture.timeperframe;
            if(!t.numerator || t.denominator!=uint64_t(t.numerator)*(type==input ? operating : video)) return false;
        }
        return true;
    }
    bool bitrate(unsigned mbps) {
        v4l2_control c{V4L2_CID_MPEG_VIDEO_BITRATE,int(mbps*500000)};
        return TEMP_FAILURE_RETRY(ioctl(fd(),VIDIOC_S_CTRL,&c))==0;
    }
    void submit(const Message &m) {
        require(m.slot<slots && !queued[m.slot] && m.pts>0,"Invalid or busy DMA slot");
        auto slot=std::find_if(pending.begin(),pending.end(),[](const auto &p){return !p.pts;});
        require(slot!=pending.end(),"Too many pending frames");
        if(m.flags) setting(V4L2_CID_MPEG_VIDEO_FORCE_KEY_FRAME,1,"request IDR");
        *slot=m; slot->qbuf_ns=timestamp();
        queue(input,m.slot,m.pts);
        queued[m.slot]=true;
    }
    void drain(v4l2_buf_type type) {
        for(;;) {
            v4l2_buffer b{}; v4l2_plane p{};
            b.type=type; b.memory=V4L2_MEMORY_DMABUF; b.length=1; b.m.planes=&p;
            if(TEMP_FAILURE_RETRY(ioctl(fd(),VIDIOC_DQBUF,&b))<0) {
                if(errno==EAGAIN) return;
                check(-1,"VIDIOC_DQBUF");
            }
            require(!(b.flags&V4L2_BUF_FLAG_ERROR),"Encoder returned an invalid buffer");
            if(type==input) {
                require(b.index<slots && queued[b.index],"Unknown input slot");
                queued[b.index]=false;
                post(channel,{Release,eye,b.index});
                continue;
            }
            const auto ready=timestamp();
            auto &buf=compressed.at(b.index);
            require(p.bytesused>p.data_offset && p.bytesused<=buf.size,"Invalid compressed buffer bounds");
            const int64_t pts=int64_t(b.timestamp.tv_sec)*1000000+b.timestamp.tv_usec;
            auto frame=std::find_if(pending.begin(),pending.end(),[&](const auto &f){return f.pts==pts;});
            require(pts>0 && frame!=pending.end(),"Unmatched V4L2 timestamp");
            const uint32_t bytes=p.bytesused-p.data_offset;
            buf.sync(DMA_BUF_SYNC_START);
            post(channel,{Encoded,eye,frame->slot,frame->frame,(b.flags&V4L2_BUF_FLAG_KEYFRAME)?1u:0u,bytes,pts,
                          frame->qbuf_ns,ready,frame->operating_hz});
            transfer(channel,static_cast<uint8_t *>(buf.address)+p.data_offset,bytes);
            buf.sync(DMA_BUF_SYNC_END);
            *frame={};
            queue(capture,b.index);
        }
    }
    ~Encoder() {
        if(streaming) for(auto type:{input,capture}) ioctl(fd(),VIDIOC_STREAMOFF,&type);
    }
};
void run() {
    timeouts(channel,3000);
    Config cfg{}; receive(channel,&cfg,sizeof(cfg));
    require(cfg.valid(),"Invalid V4L2 configuration");
    Encoder enc[2];
    for(unsigned i=0;i<2;++i) enc[i].configure(cfg,i);
    auto &a=enc[0].layout,&b=enc[1].layout;
    require(a.bytes==b.bytes && a.frame==b.frame && a.flags==b.flags,"Different eye layouts");
    post(channel,a);
    ControlReport reports[]{enc[0].start(),enc[1].start()};
    post(channel,{Ready});
    transfer(channel,reports,sizeof(reports));
    timeouts(channel,500);
    bool stopping=false;
    OperatingRate operating;
    for(;;) {
        bool busy=enc[0].outstanding() || enc[1].outstanding();
        if(stopping && !busy) { post(channel,{Done}); return; }
        pollfd fds[]={{channel,POLLIN,0},{enc[0].fd(),enc[0].events(),0},{enc[1].fd(),enc[1].events(),0}};
        int n=TEMP_FAILURE_RETRY(poll(fds,3,busy?1000:30000));
        check(n,"encoder poll");
        require(n>0,"V4L2 idle or output timeout");
        for(unsigned i=0;i<2;++i) {
            auto events=fds[i+1].revents;
            require(!(events&(POLLERR|POLLNVAL|POLLHUP)),"V4L2 device disconnected");
            if(events&POLLOUT) enc[i].drain(input);
            if(events&POLLIN) enc[i].drain(capture);
        }
        if(!fds[0].revents) continue;
        if(!(fds[0].revents&POLLIN)) return;
        auto m=next(channel);
        require(!stopping,"Unexpected request after stop");
        if(m.kind==Stop) { stopping=true; continue; }
        if(m.kind==Rate && m.bytes>=10 && m.bytes<=200) {
            if(!enc[0].bitrate(m.bytes)) post(channel,{Rejected});
            else if(!enc[1].bitrate(m.bytes)) {
                require(enc[0].bitrate(cfg.mbps),"Bitrate rollback failed");
                post(channel,{Rejected});
            } else { cfg.mbps=m.bytes; post(channel,{Applied}); }
            continue;
        }
        require(m.kind==Frame && m.eye<2,"Unknown V4L2 request");
        m.operating_hz=operating.apply(m.operating_hz,cfg.hz,
            [&](unsigned i,unsigned hz){return enc[i].operating_rate(hz);},
            [&](unsigned i,unsigned hz){return enc[i].rates_match(hz,cfg.hz);});
        enc[m.eye].submit(m);
    }
}
}
int main() {
    try { run(); return 0; }
    catch(const std::exception &e) {
        try {
            auto n=uint32_t(std::min<size_t>(511,strlen(e.what())));
            post(channel,{Error,0,0,0,0,n}); transfer(channel,e.what(),n);
        } catch(...) {}
        return 1;
    }
}
