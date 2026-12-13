#!/bin/sh
# KPM runs this after unpacking the package, also for an upgrade. When it
# fails, KPM runs uninstall.sh, which must then leave the Inkling that was
# already there alone: "unfinished" tells it so.
R="${INKLING_ROOT:-/mnt/us}"
APP="$R/extensions/inkling"
OLD="$R/extensions/inkling.old"
cd "$(dirname "$0")" && touch unfinished && cd files || exit 1

if ps axw 2>/dev/null | grep -v grep | grep -qE "bin/inkling ui|inkling-ui ui"; then
    echo "Inkling is open. Close it first, then try again."
    exit 1
fi
chmod +x extensions/inkling/bin/inkling extensions/inkling/launch.sh
ver="$(extensions/inkling/bin/inkling version 2>/dev/null)"
[ -n "$ver" ] || { echo "Inkling doesn't run on this Kindle. It needs firmware 5.16.3 or newer."; exit 1; }

mkdir -p "$R/extensions" "$R/documents"
rm -rf "$OLD"
if [ -d "$APP" ]; then mv "$APP" "$OLD" || { echo "Couldn't move the old version away."; exit 1; }; fi
if ! mv extensions/inkling "$APP"; then
    rm -rf "$APP"
    [ ! -d "$OLD" ] || mv "$OLD" "$APP"
    echo "Couldn't put Inkling in place. The old version is back."
    exit 1
fi
# fonts somebody added themselves
for d in reading fallback; do
    [ ! -d "$OLD/fonts/$d" ] || cp -R "$OLD/fonts/$d/." "$APP/fonts/$d/" 2>/dev/null
done
rm -rf "$OLD"
cp documents/Inkling.sh "$R/documents/Inkling.sh"
if [ -d "$R/koreader/plugins" ]; then
    rm -rf "$R/koreader/plugins/inkling.koplugin"
    cp -R koreader/plugins/inkling.koplugin "$R/koreader/plugins/"
fi
cd .. && rm -rf files unfinished   # no need to keep it twice
sync
echo "$ver is installed. Open it from your library, KUAL or KOReader."
