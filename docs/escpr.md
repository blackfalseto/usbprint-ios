# ESC/P-R notes for Epson L-series ink tank printers

Epson L-series (L3210, L3110, L121, L120, L3150, ...) speak ESC/P-R.
This is a page printer protocol (not receipt ESC/POS). Key points
learned from the public Epson ESC/P-R Reference Manual and community
notes (e.g. escpos-python issues, Epson SDK docs).

## Device basics

- USB class 7 (printer), bulk IN + bulk OUT endpoints on interface 0.
- Default resolution: 360 dpi (horizontal and vertical).
- A4 portrait at 360 dpi: 2976 x 4200 dots.

## Minimal printing sequence

```
1B 40                      ESC @    initialize printer
1B 28 43 04 00 ...         ESC ( C  set page length in dots
1D 76 30 00 xL xH yL yH    GS v 0   raster graphics
   <bitmap rows>                     then raw 1-bit-per-pixel data
0C                          FF       form feed = print & eject
```

## Raster command (GS v 0)

```
1D 76 30 m xL xH yL yH data...
```

- m: 0 = normal, 1 = double width, 2 = double height, 3 = quadruple
- xL xH: number of bytes per row (little endian)
- yL yH: number of rows (little endian)
- data: rows * bytes-per-row bytes, MSB = leftmost pixel.
  1 = ink, 0 = blank.

## Page length

ESC ( C pL pH nL nH - sets page length in dots. pL pH = 4, 0 (length
of parameter), nL nH = page length. For continuous paper you can omit
this and rely on form feed.

## What is NOT needed for basic image printing

- Color commands (L3210 is CMYK but 1-bit monochrome raster prints
  black only by default - good enough for documents).
- Page margin commands (optional, defaults are fine).
- Landscape (rotate the bitmap yourself in software).

## Gotchas

- The printer has a hardware print buffer; sending a full A4 page in
  one bulk transfer can stall. Send in bands (e.g. 64 rows at a time)
  and read the bulk IN endpoint occasionally for status.
- If the printer receives an invalid command it can silently stop -
  always send ESC @ first and form feed last.
- Epson L-series have "print head cleaning" states where the first job
  after idle may take 10-20 s before any output appears. This is
  normal.

## References

- Epson ESC/P-R Reference Manual (search: "Epson ESC/P-R Reference
  Manual PDF", publicly available from Epson's developer site).
- escpos-python project has a related `Epson` backend that covers the
  raster command framing.
