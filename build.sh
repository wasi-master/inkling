#!/bin/sh
# Builds build/inkling (installed as bin/inkling on the device) for kindlehf
# (FW >= 5.16.3, glibc 2.35) with Zig, then assembles the installable folder
# in dist/. No Docker, no SDK: headers come from Homebrew and we link against
# the device's own libraries in sysroot/.
set -e
cd "$(dirname "$0")"
B=/opt/homebrew
mkdir -p build/inc dist
ln -sfn $B/include/fontconfig build/inc/fontconfig
(cd package && xxd -i setup.html) > build/inc/setup_page.h
CFLAGS="-target arm-linux-gnueabihf.2.35 -mcpu=cortex_a7 -O2 -std=gnu11 -Wall -Wextra -Wno-unused-parameter \
  -Wno-missing-field-initializers -Wno-sign-compare -D_GNU_SOURCE \
  -I$B/include/cairo -I$B/include/freetype2 -I$B/include/harfbuzz -Ibuild/inc \
  -Ithird_party/cjson -Ithird_party/curl/include"
[ build/cJSON.o -nt third_party/cjson/cJSON.c ] || zig cc $CFLAGS -w -c third_party/cjson/cJSON.c -o build/cJSON.o
zig cc $CFLAGS -s -o build/inkling \
  src/main.c src/util.c src/gfx.c src/text.c src/md.c src/net.c src/store.c src/ai.c src/qr.c src/web.c src/input.c src/ui.c \
  build/cJSON.o \
  -Lsysroot/usr/lib -lcairo -lfreetype -lharfbuzz -lm -lpthread -ldl \
  -Wl,--allow-shlib-undefined

# Installable layout: /mnt/us/extensions/inkling/...
D=dist/extensions/inkling
rm -rf dist/extensions && mkdir -p $D/bin $D/fonts/fallback $D/fonts/reading $D/licenses
cp build/inkling $D/bin/
cp assets/fonts/*.ttf $D/fonts/
cp assets/fonts/OFL-*.txt $D/licenses/
cp third_party/cjson/LICENSE $D/licenses/cJSON.txt
cp package/launch.sh package/menu.json $D/
VER=$(sed -n 's/#define INK_VERSION "\(.*\)"/\1/p' src/common.h)
sed "s|<version>.*</version>|<version>$VER</version>|" package/config.xml > $D/config.xml
chmod +x $D/bin/inkling $D/launch.sh
rm -rf dist/koreader && mkdir -p dist/koreader/plugins
cp -R package/inkling.koplugin dist/koreader/plugins/
# Library tile: a scriptlet in documents/
rm -rf dist/documents && mkdir -p dist/documents
ICON=$(base64 < assets/icon/inkling-icon.jpg | tr -d '\n')
sed "s|@ICON@|$ICON|" package/Inkling.sh > dist/documents/Inkling.sh
# One zip that mirrors the Kindle's USB drive: unzip onto it and eject.
mkdir -p dist/zip && rm -f dist/zip/*.zip
(cd dist && COPYFILE_DISABLE=1 zip -qr -X zip/Inkling-$VER.zip extensions documents koreader)
ls -la build/inkling dist/zip
./package.sh
