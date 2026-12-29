/* SPDX-License-Identifier: GPL-3.0-or-later
 * VIDAA frontend to the unmodified Moonlight protocol/control libraries.
 * Device-specific rendering remains explicit; no fake renderer success.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <dlfcn.h>
#include <signal.h>
#include <stdint.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#include <poll.h>
#include <stdarg.h>
#include <time.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libswscale/swscale.h>
#include <openssl/crypto.h>
#include "client.h"
#include "http.h"
void http_cleanup(void); // Defined in http.c, missing from its header.
#include <uuid/uuid.h>
#include "errors.h"
#include "browser_mux.h"
#include "mouse_mode.h"
#define KEY_DIR "/APPS/tiles/moonlight/server/keys/moonlight"
#define FRAME_PATH "/APPS/alvidaa/launcher/native/moonlight-frame.jpg"
/* Callback/reporting threads and the signal handler share lock-free integers. */
_Static_assert(ATOMIC_INT_LOCK_FREE==2,"TV telemetry requires lock-free int atomics");
enum {STOP_NONE,STOP_SIGNAL,STOP_CONNECTION,STOP_MUX,STOP_INPUT,STOP_COMMAND};
static _Atomic int stopping,stop_cause;
static AVCodecContext *decoder,*jpeg;
static AVFrame *decoded_frame,*jpeg_frame;
static struct SwsContext *scaler;
static _Atomic unsigned received_frames,decoded_frames,published_frames;
static _Atomic int last_server_frame;
static double last_publish;
static int mux_with_audio;
static int browser_renderer,video_width,video_height,video_fps,video_format,mux_failures,profile_4k_fps,profile_1080p_fps;
static int raw_renderer,raw_codec,raw_fhd,raw_fps,audio_samples,format_reported,continuous;
static uint64_t audio_epoch,audio_sample_count;
static _Atomic unsigned audio_packets;
static uint64_t microseconds(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (uint64_t)t.tv_sec*1000000ULL+t.tv_nsec/1000;}
static double milliseconds(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1000.0+t.tv_nsec/1000000.0;}
static void stop_signal(int n){(void)n;stop_cause=STOP_SIGNAL;stopping=1;}
static void string(const char *s){
    putchar('"');if(s)for(unsigned i=0;s[i]&&i<2048;i++){
        unsigned char c=(unsigned char)s[i];
        if(c=='"'||c=='\\')printf("\\%c",c);else if(c<32)printf("\\u%04x",c);else putchar(c);
    }putchar('"');
}
static int error(const char *stage,int code,const char *detail){
    printf("{\"ok\":false,\"stage\":");string(stage);printf(",\"code\":%d,\"error\":",code);string(detail);puts("}");return 1;
}
static int prepare_keys(void){
    if(mkdir(KEY_DIR,0700)<0&&errno!=EEXIST)return -1;
    struct stat st;if(lstat(KEY_DIR,&st)<0||!S_ISDIR(st.st_mode)||st.st_uid!=getuid()){errno=EPERM;return -1;}
    if(chmod(KEY_DIR,0700)<0)return -1;
    const char *name=KEY_DIR "/uniqueid.dat";
    int fd=open(name,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
    if(fd<0)return errno==EEXIST?0:-1;
    unsigned char bytes[8];char text[17];int random=open("/dev/urandom",O_RDONLY|O_CLOEXEC);
    if(random<0){close(fd);unlink(name);return -1;}
    ssize_t n=read(random,bytes,sizeof(bytes));close(random);
    if(n!=(ssize_t)sizeof(bytes)){close(fd);unlink(name);errno=EIO;return -1;}
    for(unsigned i=0;i<8;i++)snprintf(text+i*2,3,"%02X",bytes[i]);
    int result=write(fd,text,16)==16&&fsync(fd)==0?0:-1;close(fd);if(result)unlink(name);return result;
}
static int private_host(const char *text){
    struct in_addr a;if(inet_pton(AF_INET,text,&a)!=1)return 0;uint32_t ip=ntohl(a.s_addr);
    return (ip>>24)==10||(ip>>16)==0xc0a8||(ip>>20)==0xac1||(ip>>24)==127;
}
static int codecs(void){
    void *state=NULL;const AVCodec *c;int first=1;
    printf("{\"ok\":true,\"client\":\"vidaa-moonlight-v1\",\"uid\":%lu,\"avcodecVersion\":%u,\"openssl\":",(unsigned long)getuid(),avcodec_version());string(OpenSSL_version(0));
    printf(",\"videoDecoders\":[");
    while((c=av_codec_iterate(&state))!=NULL){
        if(!av_codec_is_decoder(c)||c->type!=AVMEDIA_TYPE_VIDEO||(c->id!=AV_CODEC_ID_H264&&c->id!=AV_CODEC_ID_HEVC&&c->id!=AV_CODEC_ID_AV1))continue;
        if(!first)putchar(',');first=0;printf("{\"name\":");string(c->name);printf(",\"capabilities\":%d,\"hwConfigs\":[",c->capabilities);
        for(int i=0;i<16;i++){const AVCodecHWConfig *h=avcodec_get_hw_config(c,i);if(!h)break;if(i)putchar(',');printf("{\"deviceType\":%d,\"pixelFormat\":%d,\"methods\":%d}",h->device_type,h->pix_fmt,h->methods);}
        printf("]}");
    }printf("],\"jpegEncoderAvailable\":%s,\"swscaleVersion\":%u,\"presentationAvailable\":false",avcodec_find_encoder(AV_CODEC_ID_MJPEG)?"true":"false",swscale_version());
    const AVCodec *aac=avcodec_find_encoder_by_name("aac"),*opus=avcodec_find_decoder_by_name("opus");
    printf(",\"audio\":{\"nativeOpusDecoderAvailable\":%s,\"aacEncoderAvailable\":%s,\"aacSampleFormats\":[",opus?"true":"false",aac?"true":"false");
    if(aac&&aac->sample_fmts)for(int i=0;i<32&&aac->sample_fmts[i]!=AV_SAMPLE_FMT_NONE;i++){if(i)putchar(',');printf("%d",aac->sample_fmts[i]);}
    printf("],\"aacSampleRates\":[");
    if(aac&&aac->supported_samplerates)for(int i=0;i<32&&aac->supported_samplerates[i];i++){if(i)putchar(',');printf("%d",aac->supported_samplerates[i]);}
    printf("]},\"rtcTlsSymbols\":{");
    const char *tls_names[]={"DTLS_method","SSL_CTX_new","SSL_CTX_set_tlsext_use_srtp","SSL_get_selected_srtp_profile","SSL_export_keying_material"};
    void *tls=dlopen("libssl.so.1.1",RTLD_NOW|RTLD_LOCAL);
    for(unsigned i=0;i<sizeof(tls_names)/sizeof(tls_names[0]);i++){if(i)putchar(',');string(tls_names[i]);printf(":%s",tls&&dlsym(tls,tls_names[i])?"true":"false");}
    if(tls)dlclose(tls);puts("}}");return 0;
}
static int publish_frame(AVFrame *frame){
    if(milliseconds()-last_publish<125)return 0;last_publish=milliseconds();
    if(!jpeg){
        const AVCodec *codec=avcodec_find_encoder(AV_CODEC_ID_MJPEG);if(!codec)return -1;
        jpeg=avcodec_alloc_context3(codec);if(!jpeg)return -1;
        jpeg->width=960;jpeg->height=540;jpeg->pix_fmt=AV_PIX_FMT_YUVJ420P;jpeg->time_base=(AVRational){1,8};jpeg->thread_count=1;
        if(avcodec_open2(jpeg,codec,NULL)<0)return -1;
        jpeg_frame=av_frame_alloc();if(!jpeg_frame)return -1;
        jpeg_frame->width=jpeg->width;jpeg_frame->height=jpeg->height;jpeg_frame->format=jpeg->pix_fmt;
        if(av_frame_get_buffer(jpeg_frame,32)<0)return -1;
    }
    scaler=sws_getCachedContext(scaler,frame->width,frame->height,frame->format,jpeg->width,jpeg->height,jpeg->pix_fmt,SWS_FAST_BILINEAR,NULL,NULL,NULL);
    if(!scaler||av_frame_make_writable(jpeg_frame)<0)return -1;
    sws_scale(scaler,(const uint8_t * const*)frame->data,frame->linesize,0,frame->height,jpeg_frame->data,jpeg_frame->linesize);
    jpeg_frame->pts=published_frames;
    if(avcodec_send_frame(jpeg,jpeg_frame)<0)return -1;
    AVPacket *packet=av_packet_alloc();if(!packet)return -1;
    int result=-1;
    if(avcodec_receive_packet(jpeg,packet)==0&&packet->size>0&&packet->size<2*1024*1024){
        flockfile(stdout);printf("{\"event\":\"jpeg\",\"bytes\":%d}\n",packet->size);
        int written=fwrite(packet->data,1,(size_t)packet->size,stdout)==(size_t)packet->size&&fputc('\n',stdout)!=EOF&&fflush(stdout)==0;
        funlockfile(stdout);if(written){published_frames++;result=0;}
    }
    av_packet_free(&packet);return result;
}
static int video_setup(int format,int width,int height,int fps,void *context,int flags){
    (void)context;(void)flags;(void)fps;
    /* Explicit first product slice: small SDR software preview, never 4K120. */
    if(width>3840||height>2160||(format!=VIDEO_FORMAT_H264&&format!=VIDEO_FORMAT_H265&&!(raw_renderer&&format==VIDEO_FORMAT_AV1_MAIN8)))return -1;
    if(!browser_renderer&&!raw_renderer&&(width>1280||height>720||format!=VIDEO_FORMAT_H264))return -1;
    video_width=width;video_height=height;video_fps=fps;video_format=format;
    if(raw_renderer){printf("{\"event\":\"video-ready\",\"decoder\":\"TV WebRTC receiver\",\"width\":%d,\"height\":%d}\n",width,height);fflush(stdout);return 0;}
    if(browser_renderer){printf("{\"event\":\"video-ready\",\"decoder\":\"TV video player\",\"width\":%d,\"height\":%d}\n",width,height);fflush(stdout);return 0;}
    const AVCodec *codec=avcodec_find_decoder_by_name("h264");if(!codec)return -1;
    decoder=avcodec_alloc_context3(codec);if(!decoder)return -1;
    decoder->width=width;decoder->height=height;decoder->thread_count=2;decoder->flags|=AV_CODEC_FLAG_LOW_DELAY;
    decoded_frame=av_frame_alloc();if(!decoded_frame||avcodec_open2(decoder,codec,NULL)<0)return -1;
    printf("{\"event\":\"video-ready\",\"decoder\":\"h264\",\"width\":%d,\"height\":%d,\"previewFpsLimit\":8,\"target4k120\":false}\n",width,height);fflush(stdout);return 0;
}
static int video_submit(PDECODE_UNIT unit){
    if(stopping)return DR_OK;
    last_server_frame=unit->frameNumber;
    if(raw_renderer){
        if(unit->fullLength<=0||unit->fullLength>2*1024*1024)return DR_NEED_IDR;
        uint8_t *data=malloc(unit->fullLength);if(!data)return DR_NEED_IDR;int size=0;
        for(PLENTRY e=unit->bufferList;e;e=e->next){if(e->length<=0||e->length>unit->fullLength-size){free(data);return DR_NEED_IDR;}memcpy(data+size,e->data,e->length);size+=e->length;}
        if(size!=unit->fullLength){free(data);return DR_NEED_IDR;}
        received_frames++;flockfile(stdout);
        if(!format_reported&&raw_codec==VIDEO_FORMAT_H264){
            for(int i=0;i+7<size;i++){int at=-1;if(!data[i]&&!data[i+1]&&data[i+2]==1)at=i+3;else if(!data[i]&&!data[i+1]&&!data[i+2]&&data[i+3]==1)at=i+4;
                if(at>=0&&at+3<size&&(data[at]&31)==7){printf("{\"event\":\"encoded-format\",\"h264ProfileLevelId\":\"%02X%02X%02X\"}\n",data[at+1],data[at+2],data[at+3]);format_reported=1;break;}}
        }
        printf("{\"event\":\"encoded\",\"bytes\":%d,\"timeUs\":%llu,\"keyFrame\":%s}\n",size,(unsigned long long)microseconds(),unit->frameType==FRAME_TYPE_IDR?"true":"false");
        int ok=fwrite(data,1,size,stdout)==(size_t)size&&fputc('\n',stdout)!=EOF&&fflush(stdout)==0;
        funlockfile(stdout);free(data);if(ok)published_frames++;return ok?DR_OK:DR_NEED_IDR;
    }
    if(browser_renderer){
        received_frames++;
        if(browser_mux_submit(unit,video_width,video_height,video_fps,video_format,mux_with_audio)<0){if(++mux_failures>=3){stop_cause=STOP_MUX;stopping=1;}return DR_NEED_IDR;}
        return DR_OK;
    }
    if(unit->fullLength<=0||unit->fullLength>2*1024*1024)return DR_NEED_IDR;
    AVPacket *packet=av_packet_alloc();if(!packet||av_new_packet(packet,unit->fullLength)<0){av_packet_free(&packet);return DR_NEED_IDR;}
    int offset=0;
    for(PLENTRY e=unit->bufferList;e;e=e->next){if(e->length<=0||e->length>unit->fullLength-offset){av_packet_free(&packet);return DR_NEED_IDR;}memcpy(packet->data+offset,e->data,e->length);offset+=e->length;}
    if(offset!=unit->fullLength){av_packet_free(&packet);return DR_NEED_IDR;}
    received_frames++;int result=avcodec_send_packet(decoder,packet);av_packet_free(&packet);
    if(result<0)return DR_NEED_IDR;
    while(avcodec_receive_frame(decoder,decoded_frame)==0){decoded_frames++;publish_frame(decoded_frame);av_frame_unref(decoded_frame);}
    return DR_OK;
}
static void video_cleanup(void){browser_mux_close();avcodec_free_context(&decoder);avcodec_free_context(&jpeg);av_frame_free(&decoded_frame);av_frame_free(&jpeg_frame);sws_freeContext(scaler);scaler=NULL;}
static void stage_start(int stage){printf("{\"event\":\"stage\",\"stage\":%d}\n",stage);fflush(stdout);}
static void stage_failed(int stage,int code){printf("{\"event\":\"stage-failed\",\"stage\":%d,\"code\":%d}\n",stage,code);fflush(stdout);stop_cause=STOP_CONNECTION;stopping=1;}
static void terminated(int code){printf("{\"event\":\"terminated\",\"code\":%d}\n",code);fflush(stdout);stop_cause=STOP_CONNECTION;stopping=1;}
static void log_message(const char *format,...){(void)format;/* Never forward protocol URLs or encryption material. */}
static int audio_init(int configuration,const POPUS_MULTISTREAM_CONFIGURATION opus,void *context,int flags){
    (void)configuration;(void)context;(void)flags;
    if(opus->sampleRate!=48000||opus->channelCount!=2||opus->streams!=1||opus->coupledStreams!=1||opus->samplesPerFrame<1)return -1;
    audio_samples=opus->samplesPerFrame;audio_epoch=audio_sample_count=0;
    printf("{\"event\":\"audio-ready\",\"sampleRate\":48000,\"channels\":2,\"samplesPerFrame\":%d}\n",audio_samples);fflush(stdout);return 0;
}
static void audio_sample(char *sample,int bytes){
    if(stopping||bytes<1||bytes>4096)return;
    if (mux_with_audio) {
        if (browser_mux_audio(sample,bytes,microseconds()) < 0) {
            puts("{\"event\":\"audio-mux-error\"}"); fflush(stdout);
            stop_cause=STOP_MUX;stopping=1;
        }
        return;
    }
    if(!audio_epoch)audio_epoch=microseconds();
    uint64_t stamp=audio_epoch+audio_sample_count*1000000ULL/48000;audio_sample_count+=audio_samples;
    flockfile(stdout);printf("{\"event\":\"audio\",\"bytes\":%d,\"timeUs\":%llu}\n",bytes,(unsigned long long)stamp);
    int ok=fwrite(sample,1,bytes,stdout)==(size_t)bytes&&fputc('\n',stdout)!=EOF&&fflush(stdout)==0;
    funlockfile(stdout);if(ok)audio_packets++;
}
static int setting(const char *name,int fallback,int minimum,int maximum){
    const char *value=getenv(name);
    if(!value||!*value)return fallback;
    char *end;long number=strtol(value,&end,10);
    return *end||number<minimum||number>maximum?fallback:(int)number;
}
static int app_asset(SERVER_DATA *server,const char *app){
    if(!server->paired||!app[0]||strspn(app,"0123456789")!=strlen(app)||strlen(app)>10)return 1;
    char unique[17]={0};FILE *id=fopen(KEY_DIR "/uniqueid.dat","r");
    if(!id)return 1;
    size_t read=fread(unique,1,16,id);fclose(id);
    if(read!=16||strspn(unique,"0123456789abcdefABCDEF")!=16)return 1;
    uuid_t uuid;char uuid_text[37],url[512];uuid_generate_random(uuid);uuid_unparse(uuid,uuid_text);
    snprintf(url,sizeof(url),"https://%s:%u/appasset?uniqueid=%s&uuid=%s&appid=%s&AssetType=2&AssetIdx=0",server->serverInfo.address,server->httpsPort,unique,uuid_text,app);
    PHTTP_DATA data=http_create_data();if(!data)return 1;
    int ok=http_request(url,data)==GS_OK&&data->size>0&&data->size<=2*1024*1024&&fwrite(data->memory,1,data->size,stdout)==data->size;
    http_free_data(data);return ok?0:1;
}
static int preview(SERVER_DATA *server,int app){
    if(!server->paired)return error("preview",EPERM,"Pair with the PC first");
    if(!browser_renderer&&!raw_renderer&&!avcodec_find_encoder(AV_CODEC_ID_MJPEG))return error("preview",ENOTSUP,"JPEG preview encoder unavailable");
    STREAM_CONFIGURATION config;LiInitializeStreamConfiguration(&config);
    config.width=1280;config.height=720;config.fps=30;config.bitrate=5000;config.packetSize=1024;config.streamingRemotely=STREAM_CFG_LOCAL;
    config.audioConfiguration=AUDIO_CONFIGURATION_STEREO;config.supportedVideoFormats=VIDEO_FORMAT_H264;config.encryptionFlags=ENCFLG_ALL;
    if(profile_1080p_fps){config.width=1920;config.height=1080;config.fps=profile_1080p_fps;config.bitrate=20000;config.supportedVideoFormats=VIDEO_FORMAT_H265;}
    if(profile_4k_fps){config.width=3840;config.height=2160;config.fps=profile_4k_fps;config.bitrate=profile_4k_fps==60?35000:profile_4k_fps==90?40000:50000;config.supportedVideoFormats=VIDEO_FORMAT_H265;}
    if(raw_renderer){config.supportedVideoFormats=raw_codec;config.colorSpace=COLORSPACE_REC_709;if(profile_4k_fps)config.bitrate=60000;else{config.fps=raw_fps;config.bitrate=raw_fhd?(raw_fps==120?35000:20000):10000;if(raw_fhd){config.width=1920;config.height=1080;}}}
    if(raw_renderer&&raw_codec==VIDEO_FORMAT_H264&&continuous){
        config.height=setting("MOON_HEIGHT",config.height,720,2160);
        config.height&=~1;config.width=(config.height*16/9)&~1;
        config.fps=setting("MOON_FPS",config.fps,30,120);
        config.bitrate=setting("MOON_BITRATE",config.bitrate,1000,80000);
    }
    // gs_start_app() rejoins whatever the PC is running and ignores the requested
    // app. Same app: rejoin it. Different app: close the old one, then launch.
    if(server->currentGame&&server->currentGame!=app){
        int quit=gs_quit_app(server);if(quit!=GS_OK)return error("quit",quit,gs_error);
        server->currentGame=0;
    }
    int result=gs_start_app(server,&config,app,setting("MOON_OPTIMIZE",0,0,1),setting("MOON_HOST_AUDIO",0,0,1),getenv("MOON_GAMEPAD") ? 1 : 0);if(result!=GS_OK)return error("launch",result,gs_error);
    http_cleanup(); // No HTTP follows. Do not hold a control connection for the whole stream.
    DECODER_RENDERER_CALLBACKS video;LiInitializeVideoCallbacks(&video);video.setup=video_setup;video.submitDecodeUnit=video_submit;video.cleanup=video_cleanup;
    CONNECTION_LISTENER_CALLBACKS connection;LiInitializeConnectionCallbacks(&connection);connection.stageStarting=stage_start;connection.stageFailed=stage_failed;connection.connectionTerminated=terminated;connection.logMessage=log_message;
    signal(SIGTERM,stop_signal);signal(SIGINT,stop_signal);alarm(continuous?0:!raw_renderer&&profile_4k_fps==90?660:180);
    AUDIO_RENDERER_CALLBACKS audio;LiInitializeAudioCallbacks(&audio);audio.init=audio_init;audio.decodeAndPlaySample=audio_sample;audio.capabilities=CAPABILITY_SUPPORTS_ARBITRARY_AUDIO_DURATION;
    result=LiStartConnection(&server->serverInfo,&config,&connection,&video,(raw_renderer || mux_with_audio)?&audio:NULL,NULL,0,NULL,0);
    if(result)return error("stream",result,"Moonlight stream setup failed");
    printf("{\"event\":\"connected\",\"ok\":true,\"audio\":\"%s\"}\n",raw_renderer?"Opus transport":mux_with_audio?"AAC on TV":"PC only");fflush(stdout);
    double deadline=milliseconds()+(raw_renderer?120000:profile_4k_fps==90?600000:profile_4k_fps?90000:120000),last_report=0;
    bool pad_connected = false;
    mouse.speed=config.height>1080?1.5:1;
    setvbuf(stdin, NULL, _IONBF, 0);
    while(!stopping&&(continuous||milliseconds()<deadline)){
        /* IDR frames are requested on demand via stdin ('idr') rather than every 2 s. */
        struct pollfd p={.fd=STDIN_FILENO,.events=POLLIN};
        int polled=poll(&p,1,mouse_tick(milliseconds()));
        if(polled>0&&(p.revents&(POLLHUP|POLLERR))){stop_cause=STOP_INPUT;stopping=1;}
        if(polled>0&&(p.revents&POLLIN)){
            char command[128];if(fgets(command,sizeof(command),stdin)){
                int key,down;short dx,dy;
                if(!strncmp(command,"stop",4)){stop_cause=STOP_COMMAND;stopping=1;}
                else if(!strncmp(command,"idr",3))LiRequestIdrFrame();
                else if (!strncmp(command, "pad ", 4)) {
                    unsigned mask, flags, lt, rt;
                    short lx, ly, rx, ry;
                    if (sscanf(command, "pad %u %u %u %u %hd %hd %hd %hd",
                               &mask, &flags, &lt, &rt, &lx, &ly, &rx, &ry) != 8 ||
                        mask > 1 || flags > 65535 || lt > 255 || rt > 255) continue;
                    if (mask && !pad_connected)
                        LiSendControllerArrivalEvent(0, 1, LI_CTYPE_XBOX, 0xf7ff, LI_CCAP_ANALOG_TRIGGERS);
                    struct pad_state state={mask,flags,lt,rt,lx,ly,rx,ry};
                    mouse_pad(&state,milliseconds());
                    pad_connected = mask != 0;
                }
                else if(sscanf(command,"key %d %d",&key,&down)==2&&key>=0&&key<=255&&(down==0||down==1))LiSendKeyboardEvent((short)(0x8000|key),down?KEY_ACTION_DOWN:KEY_ACTION_UP,0);
                else if(sscanf(command,"move %hd %hd",&dx,&dy)==2)LiSendMouseMoveEvent(dx,dy);
            }
        }
        if(milliseconds()-last_report>=1000){
            last_report=milliseconds();struct rusage usage;getrusage(RUSAGE_SELF,&usage);
            unsigned long long cpu=(unsigned long long)usage.ru_utime.tv_sec*1000000+usage.ru_utime.tv_usec+(unsigned long long)usage.ru_stime.tv_sec*1000000+usage.ru_stime.tv_usec;
            printf("{\"event\":\"stats\",\"received\":%u,\"decoded\":%u,\"published\":%u,\"muxed\":%u,\"serverFrame\":%d,\"pendingFrames\":%d,\"cpuUs\":%llu,\"maxRssKiB\":%ld}\n",received_frames,decoded_frames,published_frames,browser_mux_frames(),last_server_frame,LiGetPendingVideoFrames(),cpu,usage.ru_maxrss);fflush(stdout);
        }
    }
    int cause=stop_cause;
    const char *reason=cause==STOP_SIGNAL?"signal":cause==STOP_CONNECTION?"connection":cause==STOP_MUX?"mux-error":cause==STOP_INPUT?"input-closed":cause==STOP_COMMAND?"command":"deadline";
    alarm(2);LiStopConnection();printf("{\"ok\":true,\"event\":\"stopped\",\"reason\":\"%s\",\"received\":%u,\"decoded\":%u,\"published\":%u,\"muxed\":%u,\"serverFrame\":%d}\n",reason,received_frames,decoded_frames,published_frames,browser_mux_frames(),last_server_frame);return 0;
}
#include "omx_info.inc"
int main(int argc,char **argv){
    umask(077);const struct rlimit core={0,0};setrlimit(RLIMIT_CORE,&core);
    if(argc==2&&!strcmp(argv[1],"omx-info"))return inspect_omx();
    if(argc==2&&!strcmp(argv[1],"codecs")){alarm(10);return codecs();}
    if(argc<3||argc>5||!private_host(argv[2]))return error("arguments",EINVAL,"Use codecs, info HOST, apps HOST or pair HOST PIN on the private LAN");
    if(argc==5){if(strcmp(argv[4],"continuous")||(strcmp(argv[1],"rtc-h264-fhd")&&strcmp(argv[1],"browser1080p120av")&&strcmp(argv[1],"browser4k120av")&&strcmp(argv[1],"browser4k60")&&strcmp(argv[1],"browser4k90")))return error("arguments",EINVAL,"Continuous mode requires a verified playback profile");continuous=1;}
    if(strcmp(argv[1],"asset")&&strcmp(argv[1],"info")&&strcmp(argv[1],"apps")&&strcmp(argv[1],"pair")&&strcmp(argv[1],"preview")&&strcmp(argv[1],"browser")&&strcmp(argv[1],"browser1080p120av")&&strcmp(argv[1],"browser4k120")&&strcmp(argv[1],"browser4k120av")&&strcmp(argv[1],"browser4k60")&&strcmp(argv[1],"browser4k90")&&strcmp(argv[1],"rtc-av1")&&strcmp(argv[1],"rtc-av1-4k90")&&strcmp(argv[1],"rtc-av1-4k120")&&strcmp(argv[1],"rtc-h264")&&strcmp(argv[1],"rtc-h264-fhd")&&strcmp(argv[1],"rtc-h264-fhd120")&&strcmp(argv[1],"rtc-h264-4k90"))return error("arguments",EINVAL,"Unknown operation");
    if(!strcmp(argv[1],"pair")&&(argc!=4||strlen(argv[3])!=4||strspn(argv[3],"0123456789")!=4))return error("arguments",EINVAL,"Pairing requires a four-digit PIN");
    alarm(!strcmp(argv[1],"pair")?100:35);
    if(prepare_keys()<0)return error("keys",errno,"Cannot prepare private on-TV Moonlight key directory");
    SERVER_DATA server={0};int result=gs_init(&server,argv[2],47989,KEY_DIR,0,true);
    if(result!=GS_OK)return error("connect",result,gs_error?gs_error:"Host is not reachable");
    if(!strcmp(argv[1],"preview")||!strcmp(argv[1],"browser")||!strcmp(argv[1],"browser1080p120av")||!strcmp(argv[1],"browser4k120")||!strcmp(argv[1],"browser4k120av")||!strcmp(argv[1],"browser4k60")||!strcmp(argv[1],"browser4k90")||!strncmp(argv[1],"rtc-",4)){
        browser_renderer=strncmp(argv[1],"browser",7)==0;raw_renderer=!strncmp(argv[1],"rtc-",4);raw_codec=!strncmp(argv[1],"rtc-h264",8)?VIDEO_FORMAT_H264:VIDEO_FORMAT_AV1_MAIN8;raw_fhd=!strncmp(argv[1],"rtc-h264-fhd",12);raw_fps=!strcmp(argv[1],"rtc-h264-fhd120")?120:60;
        mux_with_audio=!strcmp(argv[1],"browser1080p120av")||!strcmp(argv[1],"browser4k60")||!strcmp(argv[1],"browser4k120av");
        profile_1080p_fps=!strcmp(argv[1],"browser1080p120av")?120:0;
        profile_4k_fps=strstr(argv[1],"4k60")?60:strstr(argv[1],"4k90")?90:strstr(argv[1],"4k120")?120:0;
        if(argc<4||!argv[3][0]||strspn(argv[3],"0123456789")!=strlen(argv[3]))return error("arguments",EINVAL,"App id required");
        return preview(&server,atoi(argv[3]));
    }
    if(!strcmp(argv[1],"pair")){
        result=gs_pair(&server,argv[3]);if(result!=GS_OK)return error("pair",result,gs_error);
        puts("{\"ok\":true,\"paired\":true}");return 0;
    }
    if(!strcmp(argv[1],"asset"))return argc==4?app_asset(&server,argv[3]):1;
    if(!strcmp(argv[1],"apps")){
        if(!server.paired)return error("apps",EPERM,"Pair with the PC first");
        PAPP_LIST apps=NULL;result=gs_applist(&server,&apps);if(result!=GS_OK)return error("apps",result,gs_error);
        printf("{\"ok\":true,\"apps\":[");unsigned count=0;
        for(PAPP_LIST p=apps;p&&count<100;p=p->next,count++){if(count)putchar(',');printf("{\"id\":%d,\"name\":",p->id);string(p->name);putchar('}');}puts("]}");return 0;
    }
    printf("{\"ok\":true,\"paired\":%s,\"gpu\":",server.paired?"true":"false");string(server.gpuType);printf(",\"version\":");string(server.serverInfo.serverInfoAppVersion);printf(",\"codecFlags\":%d,\"presentationAvailable\":false}\n",server.serverInfo.serverCodecModeSupport);return 0;
}
