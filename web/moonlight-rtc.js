/* SPDX-License-Identifier: GPL-3.0-or-later */
(function(root){'use strict';
function Receiver(video,send,report,lowDelay){this.lowDelay=lowDelay;this.video=video;this.send=send;this.report=report;this.peer=null;this.timer=null;this.negotiating=false;}
Receiver.prototype.offer=async function(value){
  if(this.negotiating||this.peer)return;
  this.negotiating=true;var self=this;
  try{
    var pc=this.peer=new RTCPeerConnection({iceServers:[],bundlePolicy:'max-bundle'});
    pc.ontrack=function(event){
      // Audio too: the browser keeps both in sync, so buffered audio delays the picture.
      if(self.lowDelay)try{if('jitterBufferTarget' in event.receiver)event.receiver.jitterBufferTarget=0;else if('playoutDelayHint' in event.receiver)event.receiver.playoutDelayHint=0;}catch(_){}
      if(event.track.kind==='video')self.report({rtcPlayoutDelayHintSupported:'playoutDelayHint' in event.receiver,rtcJitterBufferTargetSupported:'jitterBufferTarget' in event.receiver});if(!self.video.srcObject)self.video.srcObject=new MediaStream();self.video.srcObject.addTrack(event.track);self.video.play().catch(function(){});};
    pc.onconnectionstatechange=function(){self.report({rtcConnectionState:pc.connectionState});};
    await pc.setRemoteDescription({type:'offer',sdp:value.sdp});
    var answer=await pc.createAnswer();await pc.setLocalDescription(answer);
    if(pc.iceGatheringState!=='complete')await new Promise(function(resolve,reject){var timeout=setTimeout(function(){pc.removeEventListener('icegatheringstatechange',check);reject(new Error('ICE timeout'));},7000);function check(){if(pc.iceGatheringState==='complete'){clearTimeout(timeout);pc.removeEventListener('icegatheringstatechange',check);resolve();}}pc.addEventListener('icegatheringstatechange',check);check();});
    if(this.peer!==pc)return;
    this.send({t:'rtc-answer',sdp:pc.localDescription.sdp});
    this.timer=setInterval(function(){pc.getStats().then(function(stats){var report={rtcAudioBytes:0};stats.forEach(function(item){if(item.type==='inbound-rtp'&&(item.kind==='audio'||item.mediaType==='audio'))report.rtcAudioBytes=item.bytesReceived||0;if(item.type==='inbound-rtp'&&(item.kind==='video'||item.mediaType==='video')){
      ['framesDecoded','framesDropped','framesPerSecond','frameWidth','frameHeight','jitterBufferDelay','jitterBufferEmittedCount','totalDecodeTime','freezeCount','totalFreezesDuration','totalInterFrameDelay','totalSquaredInterFrameDelay','framesReceived','keyFramesDecoded','jitter','packetsReceived','packetsLost','pliCount','nackCount','bytesReceived'].forEach(function(key){if(Number.isFinite(item[key]))report['rtc'+key[0].toUpperCase()+key.slice(1)]=item[key];});
      if(typeof item.decoderImplementation==='string')report.rtcDecoderImplementation=item.decoderImplementation.slice(0,100);
      if(typeof item.powerEfficientDecoder==='boolean')report.rtcPowerEfficientDecoder=item.powerEfficientDecoder;
    }});self.report(report);}).catch(function(){});},1000);
  }catch(_){this.report({error:'WebRTC receiver negotiation failed'});this.close();}
  finally{this.negotiating=false;}
};
Receiver.prototype.close=function(){clearInterval(this.timer);if(this.peer)this.peer.close();this.peer=null;this.video.srcObject=null;};
root.VidaaRtcReceiver=Receiver;
})(typeof window!=='undefined'?window:globalThis);
