/* SPDX-License-Identifier: GPL-3.0-or-later
 * Original local media bridge using libdatachannel's public C API.
 * SDP/ICE credentials are private IPC messages, never diagnostic events.
 */
#include <rtc/rtc.h>
#include <nlohmann/json.hpp>
#include <openssl/rand.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>
using json = nlohmann::json;
extern "C" int vidaaChainPacer(int track,double bitsPerSecond);
extern "C" int vidaaOfferPlayoutDelay(int track,int id);
static std::mutex output_mutex;
static std::atomic<bool> gathered{false};
static bool preflight;
static int peer=-1,video_track=-1,audio_track=-1;
static uint64_t epoch_us;
static uint32_t video_base,audio_base;
static unsigned video_sent,audio_sent;
static uint64_t now_us(){return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}
static void output(const json &value){std::string text=value.dump();std::lock_guard<std::mutex> lock(output_mutex);fwrite(text.data(),1,text.size(),stdout);fputc('\n',stdout);fflush(stdout);}
static void silent_log(rtcLogLevel,const char*){}
static void on_state(int,rtcState state,void*){if(!preflight)output({{"event","rtc-state"},{"state",int(state)}});}
static void on_pli(int,void*){output({{"event","rtc-keyframe-request"}});}
static void on_gathered(int id,rtcGatheringState state,void*){
    if(state!=RTC_GATHERING_COMPLETE)return;
    gathered=true;if(preflight)return;
    int length=rtcGetLocalDescription(id,nullptr,0);
    if(length<1||length>32768){output({{"event","rtc-error"},{"stage","description"}});return;}
    std::vector<char> data(size_t(length)+1,0);
    if(rtcGetLocalDescription(id,data.data(),int(data.size()))<0){output({{"event","rtc-error"},{"stage","description"}});return;}
    // The caller must intercept this before any public status/audit collection.
    output({{"event","rtc-private-description"},{"type","offer"},{"sdp",data.data()}});
}
// Native mode: VIDAA_PLAYER names a local socket. Video goes there, sound stays on WebRTC.
static int player=-1;
static std::atomic<bool> shown{false},closing{false};
static void open_player(const char *path){
    sockaddr_un at={};at.sun_family=AF_UNIX;if(strlen(path)>=sizeof(at.sun_path))return;strcpy(at.sun_path,path);
    int s=socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);if(s<0)return;
    if(connect(s,reinterpret_cast<sockaddr*>(&at),sizeof(at))){close(s);return;} // No player: video goes over WebRTC as before.
    player=s;
    int room=1<<20;setsockopt(player,SOL_SOCKET,SO_SNDBUF,&room,sizeof(room));
    timeval wait={2,0};setsockopt(player,SOL_SOCKET,SO_SNDTIMEO,&wait,sizeof(wait));
    std::thread([]{char c;while(recv(player,&c,1,0)==1){if(c=='I')on_pli(0,nullptr);if(c=='R'&&!shown.exchange(true))output({{"event","rtc-stats"},{"sentVideo",video_sent},{"sentAudio",audio_sent}});}
        if(!closing)output({{"event","rtc-error"},{"stage","player"}});}).detach();
}
static bool send_all(const void *data,size_t size){auto p=static_cast<const char*>(data);while(size){ssize_t n=send(player,p,size,MSG_NOSIGNAL);if(n<=0)return false;p+=n;size-=size_t(n);}return true;}
static uint32_t random32(){uint32_t value=0;if(RAND_bytes(reinterpret_cast<unsigned char*>(&value),sizeof(value))!=1)throw 1;return value;}
static void checked(int result){if(result<0)throw 1;}
// live: ordinary packets, sent evenly, with a request to show every frame at once.
static void initialize(bool av1,bool paced,bool live){
    rtcInitLogger(RTC_LOG_NONE,silent_log);
    rtcConfiguration config={};config.bindAddress="127.0.0.1";config.disableAutoNegotiation=true;config.forceMediaTransport=true;config.mtu=paced?8000:1280;
    peer=rtcCreatePeerConnection(&config);checked(peer);
    checked(rtcSetStateChangeCallback(peer,on_state));checked(rtcSetGatheringStateChangeCallback(peer,on_gathered));
    uint32_t vssrc=random32(),assrc=random32();video_base=random32();audio_base=random32();epoch_us=now_us();
    if(player<0){
    rtcTrackInit v={};v.direction=RTC_DIRECTION_SENDONLY;v.codec=av1?RTC_CODEC_AV1:RTC_CODEC_H264;v.payloadType=96;v.ssrc=vssrc;v.mid="video";v.name="VIDAA Stream";v.msid="vidaa-stream";v.trackId="video";v.profile=av1?"profile=0;level-idx=5;tier=0":"profile-level-id=42e01f;packetization-mode=1;level-asymmetry-allowed=1";
    video_track=rtcAddTrackEx(peer,&v);checked(video_track);
    if(live)checked(vidaaOfferPlayoutDelay(video_track,5));
    rtcPacketizerInit vp={};vp.ssrc=vssrc;vp.cname="vidaa-video";vp.payloadType=96;vp.clockRate=90000;vp.sequenceNumber=uint16_t(random32());vp.timestamp=video_base;vp.maxFragmentSize=paced?7000:1100;vp.nalSeparator=RTC_NAL_SEPARATOR_START_SEQUENCE;vp.obuPacketization=RTC_OBU_PACKETIZED_TEMPORAL_UNIT;
    if(live)vp.playoutDelayId=5; // Minimum and maximum stay 0.
    checked(av1?rtcSetAV1Packetizer(video_track,&vp):rtcSetH264Packetizer(video_track,&vp));
    checked(rtcChainRtcpSrReporter(video_track));checked(rtcChainRtcpNackResponder(video_track,paced?4096:512));checked(rtcChainPliHandler(video_track,on_pli));
    if(paced||live)checked(vidaaChainPacer(video_track,90000000));
    }
    rtcTrackInit a={};a.direction=RTC_DIRECTION_SENDONLY;a.codec=RTC_CODEC_OPUS;a.payloadType=111;a.ssrc=assrc;a.mid="audio";a.name="VIDAA Audio";a.msid="vidaa-stream";a.trackId="audio";a.profile="minptime=5;useinbandfec=1;stereo=1;sprop-stereo=1";
    audio_track=rtcAddTrackEx(peer,&a);checked(audio_track);
    rtcPacketizerInit ap={};ap.ssrc=assrc;ap.cname="vidaa-audio";ap.payloadType=111;ap.clockRate=48000;ap.sequenceNumber=uint16_t(random32());ap.timestamp=audio_base;
    checked(rtcSetOpusPacketizer(audio_track,&ap));checked(rtcChainRtcpSrReporter(audio_track));
    checked(rtcSetLocalDescription(peer,"offer"));
}
static bool line(std::string &value){value.clear();for(size_t i=0;i<65536;i++){int c=fgetc(stdin);if(c==EOF)return false;if(c=='\n')return true;value.push_back(char(c));}return false;}
static void cleanup(){if(peer>=0){rtcClosePeerConnection(peer);if(video_track>=0)rtcDeleteTrack(video_track);if(audio_track>=0)rtcDeleteTrack(audio_track);rtcDeletePeerConnection(peer);}rtcCleanup();}
int main(int argc,char **argv){
    const rlimit limit={0,0};setrlimit(RLIMIT_CORE,&limit);
    if(argc<2||argc>3)return 2;
    bool continuous=argc==3&&!strcmp(argv[2],"continuous")&&!strcmp(argv[1],"h264");
    if(argc==3&&!continuous)return 2;
    alarm(continuous?0:190);
    preflight=!strcmp(argv[1],"preflight");
    bool av1=preflight||!strcmp(argv[1],"av1");
    bool paced=!strcmp(argv[1],"h264-paced");
    if(!av1&&strcmp(argv[1],"h264")&&!paced)return 2;
    try{
        const char *native=getenv("VIDAA_PLAYER");if(native&&*native&&continuous)open_player(native);
        initialize(av1,paced,continuous);
        if(preflight){for(int i=0;i<50&&!gathered;i++)std::this_thread::sleep_for(std::chrono::milliseconds(100));output({{"event","rtc-preflight"},{"ok",gathered.load()},{"loopbackOnly",true},{"iceServers",0}});cleanup();return gathered?0:1;}
        std::string header;
        while(line(header)){
            json value=json::parse(header,nullptr,false);if(value.is_discarded()||!value.is_object())break;
            std::string event=value.value("event",std::string());
            if(event=="stop")break;
            if(event=="rtc-answer"){
                std::string sdp=value.value("sdp",std::string());
                if(sdp.empty()||sdp.size()>32768||rtcSetRemoteDescription(peer,sdp.c_str(),"answer")<0)output({{"event","rtc-error"},{"stage","answer"}});
                continue;
            }
            if(event!="encoded"&&event!="audio")break;
            size_t size=value.value("bytes",size_t(0));if(!size||size>2*1024*1024)break;
            std::vector<char> data(size);if(fread(data.data(),1,size,stdin)!=size||fgetc(stdin)!='\n')break;
            if(player>=0&&event=="encoded"){
                struct{uint32_t bytes,key;uint64_t received;}head={uint32_t(size),value.value("keyFrame",false)?1u:0u,value.value("timeUs",now_us())};
                if(!send_all(&head,sizeof(head))||!send_all(data.data(),size)){output({{"event","rtc-error"},{"stage","player"}});break;}
                video_sent++;continue;
            }
            bool audio=event=="audio";int track=audio?audio_track:video_track;
            if(!rtcIsOpen(track))continue;
            uint64_t stamp=value.value("timeUs",now_us());uint64_t elapsed=stamp>epoch_us?stamp-epoch_us:0;uint32_t rate=audio?48000:90000;
            uint32_t ticks=uint32_t(elapsed/1000000*rate+(elapsed%1000000)*rate/1000000)+(audio?audio_base:video_base);
            checked(rtcSetTrackRtpTimestamp(track,ticks));
            if(rtcSendMessage(track,data.data(),int(data.size()))<0){output({{"event","rtc-error"},{"stage","send"}});break;}
            if(audio)audio_sent++;else video_sent++;
            if(!audio&&video_sent%120==0)output({{"event","rtc-stats"},{"sentVideo",video_sent},{"sentAudio",audio_sent}});
        }
        closing=true;if(player>=0)shutdown(player,SHUT_RDWR);
        cleanup();output({{"event","rtc-stopped"},{"sentVideo",video_sent},{"sentAudio",audio_sent}});return 0;
    }catch(...){output({{"event","rtc-error"},{"stage","setup-or-input"}});cleanup();return 1;}
}
