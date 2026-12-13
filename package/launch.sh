#!/bin/sh
# Inkling launcher. Works from KUAL (stock UI running) and from KOReader.
# Borrows the screen: saves the framebuffer, pauses whoever owns it, runs
# the app, then hands everything back, also when the app crashes.
DIR=/mnt/us/extensions/inkling
BIN="$DIR/bin/inkling"
LOCK=/tmp/inkling-ui.pid
DUMP=/var/tmp/inkling-fb.dump
LOG=/mnt/us/.inkling/launch.log

# Detach from KUAL/KOReader so their exit or menu closing can't kill us.
if [ "$1" != "--fg" ]; then
    setsid "$0" --fg </dev/null >/dev/null 2>&1 &
    exit 0
fi

if [ -f "$LOCK" ] && [ -n "$(cat "$LOCK")" ] && kill -0 "$(cat "$LOCK")" 2>/dev/null; then
    exit 0
fi
echo $$ >"$LOCK"
mkdir -p /mnt/us/.inkling
exec >>"$LOG" 2>&1
echo "--- $(date) launch"

KO_PIDS="$(pidof reader.lua)"
STOCK=no
[ -z "$KO_PIDS" ] && STOCK=yes

# Whoever owns the screen is already paused: another full-screen app (Sleeve,
# say) is open on top of it. Opening over that app would get no touches, and
# closing again would wake the screen's owner underneath it. Leave it all be.
paused() { for p in $1; do [ "$(awk '{print $3}' /proc/$p/stat 2>/dev/null)" = "T" ] && return 0; done; return 1; }
if { [ "$STOCK" = "yes" ] && paused "$(pidof awesome)"; } || { [ -n "$KO_PIDS" ] && paused "$KO_PIDS"; }; then
    echo "another app has the screen; not opening"
    rm -f "$LOCK"
    exit 0
fi

# Let KUAL's menu, the library's script launcher or KOReader's menu finish
# drawing before we take over.
if [ "$STOCK" = "yes" ]; then sleep 2; else usleep 500000 2>/dev/null || sleep 1; fi

restore() {
    trap - EXIT INT TERM HUP
    lipc-set-prop com.lab126.powerd preventScreenSaver 0
    iptables -D INPUT -p tcp --dport 8377 -j ACCEPT 2>/dev/null   # the setup page, if the app died with it open
    if [ -f "$DUMP" ]; then
        cat "$DUMP" >/dev/fb0
        rm -f "$DUMP"
    fi
    if [ "$STOCK" = "yes" ]; then
        killall -CONT awesome 2>/dev/null
        lipc-set-prop com.lab126.pillow disableEnablePillow enable
        # make the stock UI repaint itself
        lipc-set-prop com.lab126.appmgrd start app://com.lab126.booklet.home
    fi
    "$BIN" flash
    [ -n "$KO_PIDS" ] && kill -CONT $KO_PIDS
    rm -f "$LOCK"
    echo "restored"
}

cat /dev/fb0 >"$DUMP"
trap restore EXIT INT TERM HUP

if [ "$STOCK" = "yes" ]; then
    lipc-set-prop com.lab126.pillow disableEnablePillow disable
    killall -STOP awesome 2>/dev/null
else
    kill -STOP $KO_PIDS
fi
lipc-set-prop com.lab126.powerd preventScreenSaver 1

# Run from a copy in RAM: /mnt/us is a FUSE filesystem, and replacing
# bin/inkling there while it runs crashes it.
RUN="$BIN"
if cp "$BIN" /var/tmp/inkling-ui.new 2>/dev/null && mv /var/tmp/inkling-ui.new /var/tmp/inkling-ui; then
    RUN=/var/tmp/inkling-ui
fi
# INKLING_ARGS runs something other than the app itself (tests: "script file dir")
INKLING_APP_DIR="$DIR" "$RUN" ${INKLING_ARGS:-ui}
RC=$?
echo "ui exit: $RC"
restore
# The power button closed it: now let the Kindle sleep as that press meant.
[ "$RC" = "3" ] && lipc-set-prop com.lab126.powerd powerButton 1
exit 0
