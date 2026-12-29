#!/bin/sh
# Installs build/out on a rooted TV over SSH. Settings come from tv.env (see tv.env.example).
# Usage: scripts/deploy.sh install|status|player-off|player-on|uninstall     (never during a stream)
set -eu
cd "$(dirname "$0")/.."
[ ! -f tv.env ] || . ./tv.env
: "${TV_HOST:?Copy tv.env.example to tv.env and fill it in}"
O=build/out; A=/APPS/tiles/moonlight; B=/var/local/tvtools/busybox; HOOK=/var/local/otaTest.sh; USER_ID=19001
tv() { ssh -o StrictHostKeyChecking=accept-new -p "${TV_PORT:-22}" ${TV_KEY:+-i "$TV_KEY"} "root@$TV_HOST" "export PATH=/usr/local/bin:/bin:/usr/bin:/sbin:/usr/sbin:\$PATH; B=$B; A=$A; H=$HOOK; $1"; }
idle='[ -z "$($B pidof moonlight-vidaa-arm)" ] || { echo "A stream is running, nothing changed." >&2; exit 1; }'
put() { # file, mode
  sum=$(md5sum <"$O/$1" | cut -d' ' -f1)
  tv "cat >\$A/$1.new && [ \"\$(\$B md5sum <\$A/$1.new | \$B cut -d' ' -f1)\" = $sum ] && chown 0:0 \$A/$1.new && chmod $2 \$A/$1.new || { echo 'Transfer failed: $1' >&2; exit 1; }" <"$O/$1"
}
programs="moon-service moonlight-vidaa-arm vidaa-rtc-bridge-arm player/huiplayer player/run player/finish service/run service/finish"
pages="moonlight.html moonlight-rtc.js moonlight.svg LICENSE"
case "${1:-}" in
install)
  for f in $programs $pages; do [ -f "$O/$f" ] || { echo "Missing $O/$f. Run scripts/build.sh first." >&2; exit 1; }; done
  tv "[ -x \$B ] || { echo 'BusyBox is missing: '\$B >&2; exit 1; }; [ -f \$H ] || { echo 'Startup script is missing: '\$H >&2; exit 1; }; $idle
    mkdir -p \$A/player \$A/service/supervise \$A/service/logs \$A/server/keys/moonlight
    chown $USER_ID:$USER_ID \$A/service/supervise \$A/service/logs \$A/server/keys/moonlight; chmod 700 \$A/service/supervise \$A/service/logs \$A/server/keys/moonlight"
  for f in $programs; do put $f 755; done; for f in $pages; do put $f 644; done
  tv "set -e; $idle; cd \$A
    for f in $programs $pages; do [ ! -e \$f ] || cp -p \$f \$f.previous; done
    if ! grep -q 'BEGIN MOONLIGHT_VIDAA' \$H; then cp -p \$H \$H.pre-moonlight; cp -p \$H \$H.new; cat >>\$H.new <<'BOOT'

# BEGIN MOONLIGHT_VIDAA
(
    B=/var/local/tvtools/busybox; A=/APPS/tiles/moonlight
    if [ -x \$A/player/run ] && [ ! -e \$A/player/disabled ] && ! \$B sv status \$A/player >/dev/null 2>&1; then
        \$B setsid \$B runsv \$A/player </dev/null >/dev/null 2>&1 &
    fi
    if [ -x \$A/service/run ] && ! \$B sv status \$A/service >/dev/null 2>&1; then
        \$B setsid \$B chpst -u 19001:19001 \$B env -i PATH=/usr/local/bin:/usr/bin:/bin LD_LIBRARY_PATH=/usr/local/lib:/vendor/lib:/lib:/usr/lib LD_BIND_NOW=1 LC_ALL=C \$B runsv \$A/service </dev/null >/dev/null 2>&1 &
    fi
)
# END MOONLIGHT_VIDAA
BOOT
      sh -n \$H.new; mv \$H.new \$H; fi
    \$B sv -w 8 down \$A/player >/dev/null 2>&1 || true
    for f in $programs $pages; do mv \$f.new \$f; done; sync
    sed -n '/^# BEGIN MOONLIGHT_VIDAA/,/^# END MOONLIGHT_VIDAA/p' \$H >/dev/shm/moonlight-start.sh; sh /dev/shm/moonlight-start.sh; rm /dev/shm/moonlight-start.sh
    \$B sleep 2; [ -e player/disabled ] || \$B sv -w 8 up \$A/player || true; \$B sv -w 8 restart \$A/service; echo 'Installed. Page on the TV: http://127.0.0.1:8870/moonlight.html'" ;;
status) tv "\$B sv status \$A/service; \$B sv status \$A/player; grep -q 'BEGIN MOONLIGHT_VIDAA' \$H && echo 'Starts with the TV: yes' || echo 'Starts with the TV: no'; \$B grep -a PLAYER /dev/shm/moonlight-player/log 2>/dev/null | \$B tail -n 6" ;;
player-off) tv "$idle; touch \$A/player/disabled; \$B sv -w 8 down \$A/player" ;;
player-on) tv "$idle; rm -f \$A/player/disabled; \$B sv status \$A/player >/dev/null 2>&1 || { \$B setsid \$B runsv \$A/player </dev/null >/dev/null 2>&1 & \$B sleep 1; }; \$B sv -w 8 up \$A/player" ;;
uninstall) # Pairing keys are removed too; pair again after a new installation.
  tv "set -e; $idle; if grep -q 'BEGIN MOONLIGHT_VIDAA' \$H; then cp -p \$H \$H.new; sed '/^# BEGIN MOONLIGHT_VIDAA/,/^# END MOONLIGHT_VIDAA/d' \$H >\$H.new; sh -n \$H.new; mv \$H.new \$H; fi
    \$B sv -w 8 exit \$A/player >/dev/null 2>&1 || true; \$B sv -w 8 exit \$A/service >/dev/null 2>&1 || true
    \$B sleep 1; rm -rf \$A /dev/shm/moonlight-player; sync; echo Uninstalled" ;;
*) sed -n '2,3p' "$0"; exit 2 ;;
esac
