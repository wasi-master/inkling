#!/bin/sh
# Desktop build for looking at screens and testing providers:
#   ./build-host.sh && build/host/inkling snapshot out/
# Data goes to $INKLING_TEST_DIR (default: build/host/data).
set -e
cd "$(dirname "$0")"
B=/opt/homebrew
T=${INKLING_TEST_DIR:-$PWD/build/host/data}
mkdir -p build/host build/inc "$T"
(cd package && xxd -i setup.html) > build/inc/setup_page.h
[ -n "$SAN" ] && SANF="-fsanitize=address,undefined -fno-omit-frame-pointer"
FL="$SANF -O1 -g -std=gnu11 -DINK_HOST -D_GNU_SOURCE -DDATA_DIR=\"$T\" -DKEYS_DIR=\"$T/keys\" -DEXPORT_DIR=\"$T/export\" \
  -I$B/include/cairo -I$B/include/freetype2 -I$B/include/harfbuzz -I$B/include -Ibuild/inc -Ithird_party/cjson -Ithird_party/curl/include -Ithird_party/stb"
cc $FL -w -c third_party/cjson/cJSON.c -o build/host/cJSON.o
cc $FL -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-sign-compare -o build/host/inkling \
  src/main.c src/util.c src/gfx.c src/text.c src/md.c src/net.c src/store.c src/ai.c src/qr.c src/web.c src/ui.c src/host_stubs.c \
  build/host/cJSON.o -L$B/lib -lcairo -lfreetype -lharfbuzz -lm -lpthread
