#!/bin/sh
# probe.sh - USB printer probe helper
# Lists USB printer-class devices and prints known protocol hints.
# Run on the iPhone (as root) or on a Linux dev box.

set -e

echo "== lsusb-style enumeration =="
if command -v lsusb >/dev/null 2>&1; then
    lsusb
else
    echo "lsusb not installed; install libusb tools"
fi

echo ""
echo "== Known Epson L-series PID mapping (add as you confirm) =="
cat <<'EOF'
VID 04B8 (Seiko Epson)
  L3210  -> PID 1204  (TODO: confirm with --list on real device)
  L3110  -> PID ?
  L121   -> PID ?
  L120   -> PID ?
EOF

echo ""
echo "== Quick open test =="
./usbprint --list
