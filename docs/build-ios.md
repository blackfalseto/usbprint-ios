# Building and Running on iOS (Dopamine, rootless)

## Prerequisites on the iPhone

1. Jailbroken with Dopamine (iOS 15 - 16.7.x), rootless.
2. Procursus bootstrap installed (comes with Dopamine).
3. From Sileo / Zebra, install:
   - `clang` (Procursus LLVM)
   - `make`
   - `libusb` (package name: `libusb` or `libusb-1.0`)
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

Dopamine disables AMFI enforcement for entitlement checks on jailbroken
devices, but keeping the entitlement is still required for IOKit to
grant device access.

## Running

```bash
./usbprint --list       # should print "found printer: VID=04b8 PID=1204"
./usbprint              # sends a test raster band + form feed
```

If `libusb_open` fails with "access denied", the entitlements are
missing or Dopamine's tweaks are not fully loaded - respring and retry.

## Rootless paths

Dopamine (rootless) layout:

| Path | Contents |
|---|---|
| `/var/jb/usr/lib/libusb-1.0.0.dylib` | libusb shared library |
| `/var/jb/usr/include/libusb-1.0/libusb.h` | header |
| `/var/jb/root/` | your home, writable |

The Makefile detects `/var/jb` automatically when present.
