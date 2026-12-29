/* SPDX-License-Identifier: MPL-2.0
 * Original bounded pacing extension. Includes the unmodified, pinned MPL-2.0
 * libdatachannel C API translation unit to attach one C++ MediaHandler.
 * This replaces its archive object; upstream files are never modified.
 */
#include "capi.cpp"
#include "rtc_pacer.hpp"

// Negotiates the header that lets the sender cap the receiver's playout buffer.
extern "C" int vidaaOfferPlayoutDelay(int track,int id){
    return wrap([&]{auto media=getTrack(track);auto description=media->description();
        description.addExtMap(rtc::Description::Entry::ExtMap(id,"http://www.webrtc.org/experiments/rtp-hdrext/playout-delay"));
        media->setDescription(std::move(description));return RTC_ERR_SUCCESS;});
}

extern "C" int vidaaChainPacer(int track,double bitsPerSecond){
    return wrap([&]{if(bitsPerSecond<10000000||bitsPerSecond>150000000)throw std::invalid_argument("Pacer rate");
        getTrack(track)->chainMediaHandler(std::make_shared<VidaaPacer>(bitsPerSecond));return RTC_ERR_SUCCESS;});
}
