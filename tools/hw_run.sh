#!/bin/sh
# Start a build of HL2U on the real Wii U and follow its log. Builds nothing.
#
#   sh tools/hw_run.sh [options] [-- wiiload args...]
#
#   --file F       the bundle to send (default build/engine_port/hl2u.wuhb; an .rpx works too)
#   --map "LINE"   set sd:/wiiu/hl2u/hl2u_map.txt to LINE first, e.g.
#                  --map "d1_trainstation_02 engine". The console's previous
#                  line is saved once to $STATE/map_saved.txt; --restore-map
#                  puts it back (and does nothing else)
#   --via M        force a way in: rcon | wiiload | ftp (default: the first that answers)
#   --tail S       follow the UDP log for S seconds after the launch (default 180, 0 = no)
#   --until RE     stop following at the first line matching RE (grep -E)
#   --no-launch    with --map: only set the map line
#
# How it gets the build onto the console, in this order:
#   rcon     HL2U is already running (TCP 4406 answers): the bundle is written
#            to sd:/wiiu/hl2u/hl2u_next.wuhb through the remote console
#            ("!put"), the map line likewise, and "!launch" leaves through
#            Aroma's RPX loader into the new bundle - no hands needed. The SD
#            card's own sd:/wiiu/apps/hl2u.wuhb (the HOME-menu icon) is NOT
#            touched: the next launch from the menu runs the old copy.
#   wiiload  devkitPro's wiiload to Aroma's Wiiload plugin (TCP 4299): the
#            plugin stores the file in its own temporary place on the card and
#            starts it. Extra arguments after "--" go to wiiload; whether the
#            plugin hands them to the app is not established (it never has
#            for this port: the map comes from hl2u_map.txt). The SD card's
#            hl2u.wuhb is not touched either.
#   ftp      the console is at the menu (FTP answers, the game is not running):
#            the bundle REPLACES sd:/wiiu/apps/hl2u.wuhb, and someone has to
#            start it from the Wii U menu. The script says so and then follows
#            the log anyway.
#
# The UDP log: devkitPro's udplogserver must already be running and
# appending to $UDPLOG; this follows the lines added after the launch.
set -eu

REPO=$(cd "$(dirname "$0")/.." && pwd)
HOST=${HL2U_WIIU:-192.168.1.26}
FILE="$REPO/build/engine_port/hl2u.wuhb"
UDPLOG=${HL2U_UDPLOG:-"$LOCALAPPDATA/Temp/claude/C--Users-jscha-Documents-HL2U/3ab82a92-a1e4-492a-892e-1f5ea44d24f0/scratchpad/wiiu_udp.log"}
STATE=${HL2U_KIT_STATE:-"$REPO/build/hw_kit"}
PY=${PYTHON:-python}
command -v "$PY" >/dev/null 2>&1 || PY=/c/Python314/python.exe
WIILOAD_EXE=${WIILOAD_EXE:-/c/devkitPro/tools/bin/wiiload.exe}
FTP="ftp://$HOST/fs/vol/external01"
MAP=""
VIA=""
TAIL=180
UNTIL=""
LAUNCH=1
RESTORE=0

while [ $# -gt 0 ]; do
    case "$1" in
        --file) FILE=$2; shift 2 ;;
        --map) MAP=$2; shift 2 ;;
        --restore-map) RESTORE=1; shift ;;
        --via) VIA=$2; shift 2 ;;
        --tail) TAIL=$2; shift 2 ;;
        --until) UNTIL=$2; shift 2 ;;
        --no-launch) LAUNCH=0; shift ;;
        --) shift; break ;;
        -h|--help) sed -n '2,40p' "$0"; exit 0 ;;
        *) echo "hw_run: unknown option $1" >&2; exit 2 ;;
    esac
done
mkdir -p "$STATE"

port_open() {  # host port
    "$PY" -c "import socket,sys; s=socket.socket(); s.settimeout(2); sys.exit(0 if s.connect_ex(('$1',$2))==0 else 1)"
}
ftp_up() { curl -s -m 5 --user "jake:" "$FTP/wiiu/hl2u/" --list-only >/dev/null 2>&1; }

# NEVER probe the Wiiload port (4299) with a bare connect: the plugin's
# recvwait() spins forever on a peer that closes without sending (recv
# returning 0 is not an error to it), and from then on it accepts nothing
# until the plugin is restarted (an app launch or a reboot). Whether the
# plugin is installed is read off the card over FTP instead.
wiiload_installed() {
    curl -s -m 5 --user "jake:" "$FTP/wiiu/environments/aroma/plugins/" --list-only 2>/dev/null |
        grep -qi 'wiiload\.wps'
}

if [ -z "$VIA" ]; then
    if port_open "$HOST" 4406; then VIA=rcon
    elif ftp_up; then
        if wiiload_installed; then VIA=wiiload; else VIA=ftp; fi
    else
        echo "hw_run: $HOST answers on neither 4406 (HL2U remote console) nor FTP." >&2
        echo "        Is the console on, on the LAN, at the menu or running HL2U?" >&2
        exit 2
    fi
fi
echo "hw_run: way in: $VIA"

# The map line: through FTP when the game is not running, through the remote
# console when it is. The console's first line is kept to put back later.
save_map_once() {
    [ -f "$STATE/map_saved.txt" ] && return 0
    if [ "$VIA" = rcon ]; then
        echo "hw_run: (cannot read the current map line while the game runs; not saved)"
        return 0
    fi
    curl -sS --user "jake:" "$FTP/wiiu/hl2u/hl2u_map.txt" -o "$STATE/map_saved.txt" &&
        echo "hw_run: saved the console's map line to $STATE/map_saved.txt: $(cat "$STATE/map_saved.txt")"
}
put_map() {  # file
    if [ "$VIA" = rcon ]; then
        "$PY" - "$HOST" "$1" <<'EOF'
import sys, os
sys.path.insert(0, os.path.join(os.environ.get("REPO", "."), "tools"))
import hw_kit
con = hw_kit.connect_or_die(sys.argv[1])
ok = con.put("wiiu/hl2u/hl2u_map.txt", open(sys.argv[2], "rb").read(), print)
sys.exit(0 if ok else 1)
EOF
    else
        curl -sS --user "jake:" -T "$1" "$FTP/wiiu/hl2u/hl2u_map.txt"
    fi
}
export REPO

if [ "$RESTORE" = 1 ]; then
    [ -f "$STATE/map_saved.txt" ] || { echo "hw_run: nothing saved in $STATE/map_saved.txt"; exit 1; }
    put_map "$STATE/map_saved.txt"
    echo "hw_run: map line restored: $(cat "$STATE/map_saved.txt")"
    rm -f "$STATE/map_saved.txt"
    exit 0
fi

if [ -n "$MAP" ]; then
    save_map_once
    printf '%s\n' "$MAP" > "$STATE/map_new.txt"
    put_map "$STATE/map_new.txt"
    echo "hw_run: map line set: $MAP"
fi
[ "$LAUNCH" = 1 ] || exit 0

[ -f "$FILE" ] || { echo "hw_run: no $FILE (build first)" >&2; exit 2; }
START=0
[ -f "$UDPLOG" ] && START=$(wc -c < "$UDPLOG")

case "$VIA" in
    rcon)
        ext=${FILE##*.}
        "$PY" - "$HOST" "$FILE" "wiiu/hl2u/hl2u_next.$ext" <<'EOF'
import sys, os
sys.path.insert(0, os.path.join(os.environ["REPO"], "tools"))
import hw_kit
host, path, dest = sys.argv[1:4]
data = open(path, "rb").read()
con = hw_kit.connect_or_die(host)
print("hw_run: sending %s (%d bytes) to sd:/%s" % (path, len(data), dest))
if not con.put(dest, data, lambda l: print(l) if "rcon" in l else None):
    sys.exit("hw_run: the upload failed")
con.send_line("!launch " + dest)
m = con.wait_for(r"HL2U: (rcon: launch failed|procui: RL_LaunchHomebrew|procui: quit \(relaunch\): begin)", 20, None)
print(m.string if m else "hw_run: no answer to !launch")
sys.exit(0 if m and "failed" not in m.string else 1)
EOF
        ;;
    wiiload)
        echo "hw_run: wiiload $FILE $*"
        WIILOAD="tcp:$HOST" "$WIILOAD_EXE" "$FILE" "$@"
        ;;
    ftp)
        echo "hw_run: uploading $FILE to sd:/wiiu/apps/hl2u.wuhb (replaces the card's copy)"
        curl -sS --user "jake:" -T "$FILE" "$FTP/wiiu/apps/hl2u.wuhb"
        echo "hw_run: uploaded. Nothing can start it from here: launch HL2U from the Wii U menu."
        ;;
    *) echo "hw_run: unknown --via $VIA" >&2; exit 2 ;;
esac

[ "$TAIL" -gt 0 ] 2>/dev/null || exit 0
[ -f "$UDPLOG" ] || { echo "hw_run: no UDP log at $UDPLOG (is udplogserver running?)"; exit 0; }
echo "hw_run: following $UDPLOG for ${TAIL}s${UNTIL:+ or until /$UNTIL/}"
if [ -n "$UNTIL" ]; then
    timeout "$TAIL" tail -c +$((START + 1)) -f "$UDPLOG" | while IFS= read -r l; do
        printf '%s\n' "$l"
        if printf '%s\n' "$l" | grep -qE -e "$UNTIL"; then exit 0; fi
    done
else
    timeout "$TAIL" tail -c +$((START + 1)) -f "$UDPLOG" || true
fi
