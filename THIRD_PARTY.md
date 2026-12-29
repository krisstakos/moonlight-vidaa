# Third-party code

## Submodules

Pinned to exact versions, unmodified, fetched by `scripts/setup.sh`.

| Path in `third_party/` | Version | Licence | Used for |
| --- | --- | --- | --- |
| [`moonlight-embedded`](https://github.com/moonlight-stream/moonlight-embedded) | `f32e415` | GPL-3.0 | `libgamestream`: pairing, game list, starting games |
| ↳ [`moonlight-common-c`](https://github.com/moonlight-stream/moonlight-common-c) | `b126e48` | GPL-3.0 | Streaming protocol and input |
| ↳ [`enet`](https://github.com/lsalzman/enet) | `dea6fb5` | MIT | Control connection |
| [`vidaaOS-moonlight`](https://github.com/jh1909/vidaaOS-moonlight) | `41eb9d4` | Moonlight port GPL-3.0-or-later, rest MIT | `browser_mux.*`, `mux_audio.inc`, `omx_info.inc`, `rtc_pacer.hpp` |
| [`libdatachannel`](https://github.com/paullouisageneau/libdatachannel) | 0.24.6 | MPL-2.0 | WebRTC |
| ↳ `libjuice`, `libsrtp`, `usrsctp`, `plog`, `json` | as pinned there | MPL-2.0, BSD-3-Clause, BSD-3-Clause, MIT, MIT | Parts of libdatachannel |
| [`openssl`](https://github.com/openssl/openssl) | 1.1.1w | OpenSSL and SSLeay | Headers only |
| [`FFmpeg`](https://github.com/FFmpeg/FFmpeg) | 4.4.1 | LGPL-2.1-or-later | Headers only |

While building, `scripts/build_receiver.py` changes a temporary copy of libgamestream's
`http.c`: it adds time limits, ignores proxies and limits the size of answers.

## Files based on other projects

| File here | Based on | Main changes |
| --- | --- | --- |
| `receiver/native_client.c` | vidaaOS-moonlight | Artwork, quality settings, quitting the previous game, controller input, mouse mode |
| `bridge/rtc_bridge.cpp`, `bridge/rtc_pacer_api.cpp` | vidaaOS-moonlight | Video to the TV's own player, shorter playout delay |
| `scripts/build_receiver.py`, `scripts/build_bridge.py` | vidaaOS-moonlight | Folder layout, limits on answers |
| `web/moonlight-rtc.js` | vidaaOS-moonlight | Low delay and statistics |
| `web/moonlight.svg` | `app/res/moonlight.svg` from [moonlight-qt](https://github.com/moonlight-stream/moonlight-qt) (GPL-3.0) | None, this is the official Moonlight icon |

Compare them with `third_party/vidaaOS-moonlight/projects/vidaa-stream/moonlight` and
`third_party/vidaaOS-moonlight/launcher`.

## Bundled headers

`receiver/sdk/include` holds public headers needed to link against the TV's own libraries,
each with its original notice: curl 8.5.0 (curl licence), Expat 2.6.1 (MIT), libuuid
(BSD-3-Clause), and generated configuration headers for OpenSSL and FFmpeg.

No files from the TV are included. The build creates empty stand-ins for the TV's libraries
to link against, and these are never installed.

## Go modules

[gorilla/websocket](https://github.com/gorilla/websocket) (BSD-2-Clause) and
[golang.org/x/net](https://pkg.go.dev/golang.org/x/net) (BSD-3-Clause).

Moonlight, Sunshine, Hisense, VIDAA and Steam are names of their respective owners.
