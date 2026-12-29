#!/bin/sh
# Tests, plus a scan for private data. Run before every commit.
set -eu
cd "$(dirname "$0")/.."
fail=0
for f in scripts/*.sh tv/*/run tv/*/finish; do sh -n "$f" || fail=1; done
python3 -c 'import ast,sys; [ast.parse(open(p).read(), p) for p in sys.argv[1:]]' scripts/*.py docs/demo/demo.py || fail=1
# Addresses other than the documented examples, hardware addresses, keys, tokens, home folders, mail addresses.
# receiver/sdk holds third-party headers with their authors' own notices.
if git ls-files -co --exclude-standard -- . ':!third_party' ':!receiver/sdk' ':!LICENSE' ':!scripts/check.sh' ':!service/go.sum' | xargs grep -nIE \
  -e '192\.168\.[0-9]+\.[0-9]+' -e '([0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}' -e 'PRIVATE KEY|ssh-(rsa|ed25519) |gh[pousr]_[A-Za-z0-9]{20}|github_pat_' \
  -e '/home/[a-z]|/mnt/|/Users/' -e '[A-Za-z0-9._-]+@[A-Za-z0-9-]+\.(com|net|org)' -e 'claude\.ai/' |
  grep -vE '192\.168\.(1\.(2|10|20)|10\.2|01\.4)([^0-9]|$)|02:00:5e:10:20:30|(00:){5}00|(ff:){5}ff'; then echo 'Private data found (see above).' >&2; fail=1; fi
if git ls-files -co --exclude-standard | grep -E '\.(pem|key|p12|so|o)$|tv\.env$|wake\.json$'; then echo 'These files must not be committed.' >&2; fail=1; fi
C=third_party/moonlight-embedded/third_party/moonlight-common-c/src
if [ -f $C/Limelight.h ]; then mkdir -p build; ${CC:-cc} -Wall -fsanitize=address,undefined -Ireceiver -I$C receiver/mouse_mode.test.c -lm -o build/mouse_mode.test && build/mouse_mode.test || fail=1; fi
(cd service && "${GO:-go}" vet . && "${GO:-go}" test ./...) || fail=1
[ $fail = 0 ] && echo 'All checks passed.'
exit $fail
