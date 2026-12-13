#!/bin/sh
# Copies dist/extensions/inkling (and the KOReader plugin, when KOReader is
# there) to a Kindle over SSH.
#   KINDLE=root@192.168.0.100 PORT=2222 ./deploy.sh
set -e
export COPYFILE_DISABLE=1  # no macOS ._ files on the Kindle
cd "$(dirname "$0")"
KINDLE=${KINDLE:-root@192.168.0.100}
PORT=${PORT:-2222}
SSH="ssh -o BatchMode=yes -p $PORT $KINDLE"
[ -f dist/extensions/inkling/bin/inkling ] || ./build.sh
$SSH 'mkdir -p /mnt/us/extensions'
tar -C dist/extensions -cf - inkling | $SSH 'tar -C /mnt/us/extensions -xf -'
$SSH '[ -d /mnt/us/koreader/plugins ]' && tar -C dist/koreader/plugins -cf - inkling.koplugin | $SSH 'tar -C /mnt/us/koreader/plugins -xf -'
$SSH '/mnt/us/extensions/inkling/bin/inkling version'
