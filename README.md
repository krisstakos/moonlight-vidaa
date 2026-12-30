<div align="center">

# Moonlight for Hisense VIDAA TVs

**Stream your PC games to a rooted Hisense TV in 4K at 60 FPS, with no extra box.**

[![Licence: GPL v3](https://img.shields.io/badge/licence-GPLv3-blue.svg)](LICENSE)
![Platform: VIDAA](https://img.shields.io/badge/platform-Hisense%20VIDAA-1a365d.svg)
![Host: Sunshine](https://img.shields.io/badge/host-Sunshine-f7971e.svg)
![Status: experimental](https://img.shields.io/badge/status-experimental-orange.svg)

<img src="docs/images/library.png" alt="Game library with large covers, the selected PC and the current stream quality" width="860">

</div>

The whole client runs on the TV and connects straight to
[Sunshine](https://github.com/LizardByte/Sunshine) on your PC. It is built on the
[Moonlight](https://moonlight-stream.org) libraries and shows the picture with the TV's
own low-delay video player.

> [!IMPORTANT]
> You need **root access to your own TV**. So far this has run on **one model only**: the
> Hisense 43A5FE with firmware V0000.09.09F.P0930. Other models may need changes.
> This is an unofficial hobby project, not connected to Moonlight, Sunshine or Hisense.

## Features

- **Up to 4K at 60 FPS and 80 Mbit/s**, H.264 with stereo sound
- **Low delay:** the TV's own player took about 12 ms from receiving a frame to showing it (median, on the 43A5FE)
- **Six 16:9 sizes:** 720p, 900p, 1080p, 1440p, 1800p and 4K
- **Recommended bitrate** picked for each size and frame rate, based on Moonlight's own defaults; you can still change it
- **Finds your PC by itself** and shows your games with their covers
- **Wake-on-LAN:** wakes a sleeping PC when you open the app
- **Controller support** in the menu and in games, with adjustable stick deadzone
- **Mouse mode:** use the controller as a mouse when a game or launcher needs one
- **Fallback:** if the TV's player is not running, video goes through the browser instead

| Settings | Waking the PC |
| --- | --- |
| <img src="docs/images/settings.png" alt="Settings page with resolution, frame rate, bitrate and more"> | <img src="docs/images/waking.png" alt="Message: Waking your PC, this can take a minute"> |

<sub>The pictures show the real menu page in demo mode, with invented games and addresses.
Try it on your computer: <code>python3 docs/demo/demo.py</code>, then open <code>http://127.0.0.1:8899</code>.</sub>

## How it works

<img src="docs/images/architecture.png" alt="Sunshine on the PC sends encrypted video and sound to the receiver on the TV. The bridge passes video to the player helper, which uses the TV's own decoder, and sound to the menu page. Controller input goes from the page through the service and receiver back to the PC. The service can also wake the PC.">

| Folder | What it does |
| --- | --- |
| [`receiver/`](receiver) | Talks to Sunshine: pairing, game list, stream, controller and mouse |
| [`bridge/`](bridge) | Passes video to the player helper, and sound to the page over WebRTC |
| [`player/`](player) | Shows the video with the TV's own player in low-delay mode |
| [`service/`](service) | Small local service that starts everything, finds PCs and wakes them |
| [`web/`](web) | The menu you see on the TV |
| [`tv/`](tv) | Start and restart scripts used on the TV |
| [`scripts/`](scripts) | Setup, build, install and checks |

The service listens only on the TV itself (127.0.0.1), connects only to private network
addresses, and runs without root. The player helper starts as root only to create its
socket, then gives root up. Pairing keys are created on the TV and stay there.

## Install

**You need**

- a rooted VIDAA TV you can reach over SSH as root, with BusyBox at `/var/local/tvtools/busybox`
  and a start script at `/var/local/otaTest.sh`. The [alvidaa](https://github.com/carteakey/alvidaa) project explains this part
- a PC with [Sunshine](https://github.com/LizardByte/Sunshine)
- a Linux computer to build on, with Git, Python 3 with pip, CMake, Ninja and Go 1.23 or newer

**1. Get the code and build it** (a few minutes)

```sh
git clone https://github.com/krisstakos/moonlight-vidaa.git
cd moonlight-vidaa
scripts/setup.sh     # upstream sources and compiler
scripts/build.sh     # result: build/out
```

**2. Install it on the TV**

```sh
cp tv.env.example tv.env     # then fill in your TV's address and SSH key
scripts/deploy.sh install
```

**3. Open it.** Load `http://127.0.0.1:8870/moonlight.html` in the TV's browser, or add it
as a tile in your launcher. Choose your PC, select **Pair PC**, and enter the PIN in Sunshine.

`scripts/deploy.sh status` shows whether it runs. `scripts/deploy.sh uninstall` removes
everything, including the pairing keys.

> [!NOTE]
> The parts themselves are in use on the test TV, but this installer has only been rehearsed
> on a computer, not yet on a freshly rooted TV.

## Using it

| You want to | Do this |
| --- | --- |
| Move in the menu | D-pad or left stick, **A** to select, **B** to leave settings |
| Stop the stream | **Back** on the remote |
| Switch mouse mode on or off | Hold **Start** for about a second |
| Move the pointer (mouse mode) | Left stick |
| Click (mouse mode) | **A** left, **B** right, **X** middle |
| Scroll (mouse mode) | D-pad or right stick |

**Waking the PC.** Connect once while the PC is on, so the TV learns its network address.
Wake-on-LAN must be enabled in the PC's BIOS and network card settings, and Sunshine must
start with the PC. On Windows, turn off Fast Startup to wake from a full shutdown.

**For a smooth 4K picture** use 5 GHz Wi-Fi or a cable. If it stutters, try 1440p or a lower bitrate first.

## Known limits

- Wake-on-LAN and the 900p, 1440p and 1800p sizes are new and not yet tested on a TV
- H.264 and stereo only: no HDR, HEVC, AV1 or surround sound
- 30 or 60 FPS
- Library locations, user numbers and the player's behaviour were found on one model

## Credits

This project stands on other people's work. Thank you!

| Project | Used for |
| --- | --- |
| [Moonlight Embedded](https://github.com/moonlight-stream/moonlight-embedded) and [moonlight-common-c](https://github.com/moonlight-stream/moonlight-common-c) | Pairing, app control and the streaming protocol |
| [Moonlight Qt](https://github.com/moonlight-stream/moonlight-qt) | The icon |
| [vidaaOS-moonlight](https://github.com/jh1909/vidaaOS-moonlight) by jh1909 | The VIDAA port this began from: receiver, bridge and build method |
| [alvidaa](https://github.com/carteakey/alvidaa) by Kartikey Chauhan and contributors | Root access and the launcher for these TVs |
| [libdatachannel](https://github.com/paullouisageneau/libdatachannel) | WebRTC sound and fallback video |
| [Sunshine](https://github.com/LizardByte/Sunshine) | The host on the PC |

Upstream code is included as pinned Git submodules, not copied. Versions, licences and a list
of what was changed are in [THIRD_PARTY.md](THIRD_PARTY.md). Much of this was written with AI help.

## Contributing

Reports from other TV models are welcome. Please include the model, the firmware version and
the output of `scripts/deploy.sh status`, and leave out addresses, PC names and keys.
Run `scripts/check.sh` before a pull request: it runs the tests and looks for private data.

## Licence

[GPL-3.0-or-later](LICENSE), as required by the Moonlight libraries. The files in `service/`
are also available under the [MIT licence](service/LICENSE). If you share a built version,
you must offer its source code too.
