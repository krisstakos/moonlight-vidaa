#!/bin/sh
# Fetches the pinned upstream sources and the compiler. Run once after cloning.
set -eu
cd "$(dirname "$0")/.."
get() { git -C "$1" submodule update --init --depth 1 "$2"; }
for m in moonlight-embedded libdatachannel openssl FFmpeg vidaaOS-moonlight; do get . third_party/$m; done
# Only the nested parts that are really built.
get third_party/moonlight-embedded third_party/moonlight-common-c
get third_party/moonlight-embedded/third_party/moonlight-common-c enet
for d in json libjuice libsrtp plog usrsctp; do get third_party/libdatachannel deps/$d; done
[ -x .tools/ziglang/zig ] || python3 -m pip install --quiet --no-deps --target .tools ziglang==0.14.1
echo "Ready. Next: scripts/build.sh"
