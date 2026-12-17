#!/bin/sh
# Stream the iOS root image into the userdata partition through TWRP/adb.
#
#   flash-userdata.sh ROOT.img[.simg] [--yes]
#
# THIS ERASES ANDROID USER DATA (the whole point of the port; the upstream
# project installs iOS into userdata too). Unmount /data in TWRP first.
# The image is streamed from this PC, so it never has to fit on the phone.
set -eu
img=$1
[ "${2:-}" = "--yes" ] || {
	echo "This overwrites userdata. Re-run with --yes if that is intended." >&2
	exit 1
}
[ -f "$img" ] || { echo "no such file: $img" >&2; exit 1; }
case "$img" in
*.simg) command -v simg2img >/dev/null || { echo "need simg2img for sparse images" >&2; exit 1; }
        expand() { simg2img "$img" -; } ;;
*)      expand() { cat "$img"; } ;;
esac
adb wait-for-device
echo "streaming $img ($(stat -c %s "$img") bytes) to /dev/block/by-name/userdata ..."
expand | adb shell dd of=/dev/block/by-name/userdata bs=4M
adb shell sync
echo "done"
