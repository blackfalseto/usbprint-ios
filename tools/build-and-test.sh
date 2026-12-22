#!/bin/sh
# One-shot build + test for iPhone (roothide Bootstrap).
# Usage: sh build-and-test.sh
# Prerequisites: clang, make, libusb-1.0-0-dev, ldid installed via Sileo/apt.

set -e
cd "$(dirname "$0")/../src/core"

echo "== Checking escpr2 library =="
ls -la ../../escpr2/escprlib/lib/libescpr2_aarch64.a

echo "== Checking symbols exist in library =="
nm ../../escpr2/escprlib/lib/libescpr2_aarch64.a 2>/dev/null | grep -c "T epsInitDriver" || echo "epsInitDriver MISSING"
nm ../../escpr2/escprlib/lib/libescpr2_aarch64.a 2>/dev/null | grep -c "T SendStartJob" || echo "SendStartJob MISSING"

echo "== Compiling usbprint (links Epson libescpr2_aarch64) =="
cc -O2 -std=gnu11 -I/usr/include/libusb-1.0 \
   -I../../escpr2/escprlib/include \
   -o usbprint usbprint.c chk_shims.c \
   ../../escpr2/escprlib/lib/libescpr2_aarch64.a \
   /usr/lib/libusb-1.0.a \
   -framework IOKit -framework CoreFoundation -framework Security -lobjc

echo "== Signing with entitlements =="
ldid -S../../tools/entitlements.plist ./usbprint

echo "== Listing USB devices =="
./usbprint --list || true

echo "== Generating ESC/P-R job via Epson library =="
./usbprint > /tmp/job.bin 2>/dev/null || true
ls -la /tmp/job.bin

echo "== Sending job to printer =="
./usbprint --send /tmp/job.bin || true

echo "Done. Check the printer."
