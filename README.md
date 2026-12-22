# USBPrint iOS

Print from a jailbroken iPhone or iPad directly to a USB printer over OTG - no PC, no Wi-Fi, no AirPrint.

Supported jailbreaks: Dopamine (iOS 15-16.7, rootless), palera1n (rootful and rootless), checkra1n.

Supported printers: anything that speaks ESC/P-R (Epson L3210, L3110, L121, and other Epson ink tank / inkjet models) via its USB printer class bulk endpoints.

## How it works

```
iPhone (jailbroken, roothide Bootstrap or Dopamine)
  |
  | Lightning -> USB OTG adapter -> USB cable
  v
Epson L3210 (USB device, class 7 = printer)
  |
  | bulk OUT endpoint
  v
usbprint core engine (C, userspace via libusb 1.0)
  - IOKit Darwin backend of libusb
  - claims interface 0, sends ESC/P-R commands
  - no kernel driver needed (iOS has no usblp - we replace it in userspace)
```

Three layers, one repo:

| Layer | Language | Purpose |
|---|---|---|
| `src/core` | C | libusb transport + ESC/P-R raster engine. Cross-compilable on macOS, Linux and iOS. |
| `src/service` | C / Python | `usbprintd` daemon + `usbprint` CLI. Detects plug events, exposes a small local HTTP API for the UI. |
| `src/app` | Objective-C (Tweak / app) | Minimal iOS UI: pick a PDF or image, pick printer, print. |

## Current status

`[x]` Core repo skeleton and build system
`[x]` Epson L3210 detected over USB on iPhone 8 (roothide, PID 0x1188)
`[x]` Entitlements solved: IOKit user-client access works via ldid + roothide
`[x]` Engine links Epson's official libescpr2 (aarch64) for correct ESC/P-R2 jobs
`[x]` Short commands delivered to printer (transport proven end-to-end)
`[ ]` Full job accepted by printer (pending - L3210 currently in use)
`[ ]` Raster image / PDF rendering
`[ ]` iOS UI
`[ ]` First successful page printed from iPhone 8

## Requirements

### On the iPhone (target)
- iOS 15-16.7.x, jailbroken with roothide Bootstrap (rootless), Dopamine (rootless), or palera1n
- Procursus bootstrap with `clang`, `libusb`, `ldid`, `make`
- Lightning USB camera adapter (OTG), USB A-to-B cable for the printer

### On your dev machine (host)
- macOS or Linux
- Xcode command line tools (macOS) or clang/gcc (Linux)
- Theos (for the iOS tweak/app part)

## Quick start (development on Mac/Linux)

The core engine can be developed and tested entirely on your computer with any USB printer attached.

```bash
cd src/core
make                    # builds libusbprint.a and usbprint CLI
./usbprint --list       # list USB printer-class devices
./usbprint --test-page  # print a test page on the first printer found
```

On Linux you can also test with a raw `/dev/usb/lp0` (usblp kernel driver) for comparison.

## ESC/P-R in one minute

Epson L-series inkjets speak ESC/P-R. A minimal page looks like:

```
ESC @                initialize printer
ESC ( V 2 \0 0       set absolute vertical position
GS ( L 2 \0 0 0 0    select page length / units
GS v 0 \0 ...        raster graphics: mode, xL xH yL yH, then raw bitmap rows
FF                   form feed = print & eject page
```

The full command reference is public from Epson: *ESC/P-R Reference Manual* (search "Epson ESC/P-R Reference Manual PDF"). This repo implements the subset needed for image and text printing.

## Repo layout

```
usbprint-ios/
  src/core/       C engine (transport + ESC/P-R) - portable
  src/service/    daemon + CLI for iOS
  src/app/        iOS UI (Theos tweak or native app)
  tools/          helper scripts (device probing, entitlements)
  tests/          unit tests for the raster encoder
  docs/           protocol notes, device compatibility list
```

## Roadmap

1. **Milestone 1** - print a text page from iPhone via libusb to Epson L3210 (this is the hard unlock).
2. **Milestone 2** - raster image printing (PNG -> monochrome dithering -> ESC/P-R).
3. **Milestone 3** - PDF rendering via iOS native APIs (CoreGraphics), printed as raster.
4. **Milestone 4** - iOS UI with document picker and printer picker.
5. **Milestone 5** - support other printer languages (ESC/POS for receipt printers, HP PCL via generic raw).

## Contributing

Issues and PRs welcome. When adding a printer, test with `tools/probe.sh` and append the VID/PID and protocol notes in `docs/printers.md`.

## License

MIT. See [LICENSE](LICENSE).

## Credits

- Epson for publishing the ESC/P-R reference
- libusb project for the Darwin backend that makes userspace USB on iOS possible
- The jailbreak community: checkra1n team, opa334 (Dopamine), roothide team (roothide Bootstrap), Procursus Team
