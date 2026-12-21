# Building and Running on iOS (roothide Bootstrap, rootless)

## Prerequisites on the iPhone

1. Jailbroken with roothide Bootstrap (iOS 15 - 16.7.x), rootless.
   - roothide uses the same rootless prefix `/var/jb` as Dopamine, so
     all paths in this repo work unchanged.
   - The jailbreak must be enabled (tweaks loaded) when you run the
     binary - IOKit USB access goes through the bootstrap's hooks.
2. Procursus bootstrap (comes with roothide).
3. From Sileo / Zebra, install (from the **Procursus (roothide)** repo,
   NOT the plain Procursus repo - they are not interchangeable):
   - `clang` (Procursus LLVM)
   - `make`
   - `libusb-1.0-0` and `libusb-1.0-0-dev`
   - `ldid` (for signing with entitlements)
4. Lightning to USB camera adapter (Apple or certified third party).
5. USB A-to-B cable for the printer.

## Copying the source to the device

```bash
# on your computer
scp -r usbprint-ios root@<iphone-ip>:/var/jb/root/usbprint
```

## Building on-device

```bash
cd /var/jb/root/usbprint/src/core
make            # Makefile detects /var/jb automatically
./usbprint --list
```

## Entitlements (the critical part)

iOS restricts raw USB device access via IOKit even for root. To open a
USB device with libusb on a jailbroken device, the binary needs the
`com.apple.developer.iokit-user-access` entitlement (platform
application). On a jailbroken phone we can self-sign:

Create `entitlements.plist`:

```xml
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN"
 "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>com.apple.developer.iokit-user-access</key>
    <true/>
    <key>platform-application</key>
    <true/>
    <key>com.apple.private.security.no-sandbox</key>
    <true/>
</dict>
</plist>
```

Sign the binary:

```bash
ldid -Sentitlements.plist ./usbprint
```

roothide Bootstrap handles entitlement checks through its own hooks
(`jbroot` path remapping + entitlement patching), so this plist is
usually enough. If `libusb_open` still fails with "access denied",
try adding the platform application entitlement to every library in
the chain, or check that Bootstrap is fully loaded (all tweaks active).

## Running

```bash
./usbprint --list       # should print "found printer: VID=04b8 PID=1204"
./usbprint              # sends a test raster band + form feed
```

If `libusb_open` fails with "access denied", the entitlements are
missing or Bootstrap tweaks are not fully loaded - respring and retry.

## Rootless paths

roothide Bootstrap / Dopamine (rootless) layout:

| Path | Contents |
|---|---|
| `/var/jb/usr/lib/libusb-1.0.0.dylib` | libusb shared library |
| `/var/jb/usr/include/libusb-1.0/libusb.h` | header |
| `/var/jb/root/` | your home, writable |

The Makefile detects `/var/jb` automatically when present.
