# USBPrint iOS - Core Engine (C)

Portable C implementation of the USB transport + ESC/P-R raster
encoder. Builds on macOS, Linux, and iOS (roothide Bootstrap / Dopamine, rootless).

## Files

- `usbprint.c` - single-file engine + CLI
- `Makefile` - auto-detects host OS and roothide / Dopamine rootless paths

## Build

```bash
make
```

## Test on a dev machine (Linux with printer plugged in)

```bash
./usbprint --list       # find the printer
./usbprint              # print test page
```

## Test on iPhone (roothide Bootstrap or Dopamine)

```bash
scp -r . root@<iphone-ip>:/var/jb/root/usbprint-core
ssh root@<iphone-ip>
cd /var/jb/root/usbprint-core
make
ldid -S../../tools/entitlements.plist ./usbprint
./usbprint --list
```

See `docs/build-ios.md` for the full entitlements walkthrough.
