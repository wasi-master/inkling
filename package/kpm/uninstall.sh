#!/bin/sh
# An upgrade installs over the old version, so there is nothing to remove first.
[ "$1" = upgrade ] && exit 0
R="${INKLING_ROOT:-/mnt/us}"
rm -rf "$R/extensions/inkling" "$R/koreader/plugins/inkling.koplugin"
rm -f "$R/documents/Inkling.sh"
echo "Inkling is removed. Your conversations and settings are still in the hidden folder .inkling, and your keys in /var/local/inkling."
