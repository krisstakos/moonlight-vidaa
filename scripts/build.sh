#!/bin/sh
# Builds everything for the TV into build/out, laid out as it is installed.
# Needs scripts/setup.sh once, plus Python 3, CMake, Ninja and Go 1.23 or newer (GO=path to override).
set -eu
cd "$(dirname "$0")/.."
Z=$PWD/.tools/ziglang/zig; export ZIG_GLOBAL_CACHE_DIR=$PWD/.tools/zig-cache ZIG_LOCAL_CACHE_DIR=$PWD/.tools/zig-cache-local
[ -x "$Z" ] || { echo "Run scripts/setup.sh first." >&2; exit 1; }
O=build/out; mkdir -p build $O/service $O/player
python3 scripts/build_receiver.py >build/receiver.log 2>&1 || { tail -20 build/receiver.log >&2; exit 1; }
python3 scripts/build_bridge.py >build/bridge.log 2>&1 || { tail -20 build/bridge.log >&2; exit 1; }
"$Z" cc -target arm-linux-gnueabihf.2.31 -mcpu=cortex_a7 -O2 -s -Wall -Wextra player/huiplayer.c -o $O/player/huiplayer -ldl -lpthread
"$Z" cc -target arm-linux-musleabihf -mcpu=cortex_a7 -static -O2 -s player/feed.c -o build/feed
(cd service && CGO_ENABLED=0 GOOS=linux GOARCH=arm GOARM=7 "${GO:-go}" build -trimpath -buildvcs=false -ldflags="-s -w" -o ../$O/moon-service .)
cp build/receiver/moonlight-vidaa-arm build/bridge/vidaa-rtc-bridge-arm web/* LICENSE $O/
cp tv/service/run tv/service/finish $O/service/; cp tv/player/run tv/player/finish $O/player/
chmod 755 $O/moon-service $O/*-arm $O/service/* $O/player/*
find $O -type f | sort | xargs ls -l | awk '{print $5, $9}'
