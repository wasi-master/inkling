#!/bin/sh
# Puts the files people download in dist/release, from what build.sh left in
# dist: a zip that mirrors the Kindle's drive, and the KPM package.
set -e
cd "$(dirname "$0")"
VER=$(sed -n 's/#define INK_VERSION "\(.*\)"/\1/p' src/common.h)
export COPYFILE_DISABLE=1
P=build/kpm D=dist/release
rm -rf $P $D && mkdir -p $P/files $D
cp dist/zip/Inkling-$VER.zip $D/
cp -R dist/extensions dist/documents dist/koreader $P/files/
cp package/kpm/*.sh $P/
cat > $P/manifest.json <<J
{
  "manifest_version": 2,
  "id": "inkling",
  "name": "Inkling",
  "author": "Wasi Master",
  "description": "An AI chat app that talks straight to the service you choose",
  "version": [$(echo "$VER" | tr . ,)],
  "dependencies": [],
  "supported_platforms": ["kindlehf"]
}
J
(cd $P && tar --no-xattrs -czf "$OLDPWD/$D/inkling_${VER}_kindlehf.kpkg" *)
ls -la $D
