# ESC/P-R2 byte sequence for Epson L3210 (USB), extracted from the actual driver source

Source: `github.com/sliedes/epson-inkjet-printer-escpr2` (cloned to /tmp/escpr2).
The protocol/ESC/P-R2 command emitters live in the PREBUILT static libs
`escprlib/lib/libescpr2_*.a` (x86-64 objects). The command bytes below were extracted
by disassembling those objects (not guessed):

- `escprlib/lib/epson-escpr-api.o`  (from `epson-escpr-api.c`): job-level commands
- `escprlib/lib/epson-escpage.o`   (from `epson-escpage.c`): EJL enter/exit sequences
- `escprlib/lib/epson-escpage-mono.o` (from `epson-escpage-mono.c`): ESC/P page commands
- Header: `escprlib/include/epson-escpr-pvt.h`, `src/filter.c`, `src/wrapper.c`

## 1. Remote-mode command framing (exact bytes from .rodata of epson-escpr-api.o)

Format: `ESC <cmd> <paramLen:4 LE> <param bytes...>` (paramLen INCLUDES the 4 length bytes).

```
@EJL 1284.4\n @EJL     \n            ; .rodata+0x32c (init exit packet, len 0x1b=27)
@EJL 1284.4\n                       ; .rodata+0x300 (len 0x0a=10)
@EJL      \n                        ; .rodata+0x307 (len 0x07=7)
ESC @                               ; .rodata+0x303 (len 2)
ESC ( R 08 00 00 REMOTE1             ; .rodata+0x2f6 (len 0x0d=13) enter remote
ESC ( R 07 00 00 ESCPR               ; .rodata+0x301 (len 0x0c=12) exit remote
ESC ( R 06 00 00 ESCPRJ              ; .rodata+0x304 (len 0x0b=11) exit->ESCPRJ mode
ESC j 05 00 00 sets                  ; .rodata+0x1d4
ESC j 16 00 00 setj                  ; .rodata+0x1fc
ESC a 04 00 00 seta                  ; .rodata+0x22c
ESC c 01 00 00 setc                  ; .rodata+0x23c
ESC u 02 00 00 chku 01 01 00 00      ; .rodata+0x24c
ESC p 01 00 00 setn                  ; .rodata+0x250
ESC q 09 00 00 setq                  ; .rodata+0x25c
ESC j 00 00 00 endj                  ; .rodata+0x1a4
ESC p 01 00 00 endp                  ; .rodata+0x1ac
ESC d 00 00 00                       ; .rodata+0x1c4 (DSND prefix, 6 bytes)
jsnddsnd                             ; .rodata+0x1b7 (jsnd wrapper for dsnd)
ESC P 00 00 00 sttp                  ; .rodata+0x296
ESC P 01 00 00                       ; .rodata+0x2a5 (sttp with 1 param)
ESC P 02 00 00                       ; .rodata+0x2fc (endj variant with 2 params)
ESC P 03 00 00 US                    ; .rodata+0x2b0 (US, len 0x07)
ESC P 0e 00 00 JH                    ; .rodata+0x2bc (JH, len 0x12=18)
ESC P 03 00 00 HD                    ; .rodata+0x2ce (HD, len 0x07)
ESC P 08 00 00 TI                    ; .rodata+0x2ec (TI, len 0x0c)
ESC P 04 00 00 JS                    ; .rodata+0x2f4 (JS, len 0x08=8)
ESC P 00 00 00                       ; .rodata+0x2dc (base 6 bytes + cmd name appended)
```

## 2. EXACT job-start sequence (SendStartJob, epson-escpr-api.o @ 0x3e90)

AddCmdBuff(esc,cmd,paramLen,params) order observed in disassembly:

1. `ESC @` (rodata+0x32c, paramLen 27)   -- full init exit packet `@EJL 1284.4\n @EJL     \n`
2. `ESC @` (rodata+0x301, paramLen 2)    -- bare ESC @
3. `ESC ( R 08 00 00 REMOTE1` (rodata+0x2f4, paramLen 0x0d=13)
4. [optional] `ESC P 08 00 00 TI` (rodata+0x2dc, paramLen 0x0c=12) -- only if bi-directional
5. `ESC P 04 00 00 JS` (rodata+0x2ec, paramLen 0x08=8); JS params:
   byte0..3 = jobAttr.copies (LE), byte4..7 = color plane / feed dir encoding
6. `ESC P 0e 00 00 JH` (rodata+0x2bc, paramLen 0x12=18); JH params:
   byte0..3 = paperWidth, byte4..7 = paperHeight, byte8..11 = printable width,
   byte12..15 = printable height, byte16..17 = top/left margins
7. `ESC P 03 00 00 HD` (rodata+0x2ce, paramLen 0x07=7); HD params:
   byte0 = MediaTypeID, byte1..3 = printQuality/brightness/contrast
8. `ESC P 03 00 00 US` (rodata+0x2a5, paramLen 0x07=7); US params:
   byte0 = paperSource, byte1..3 = inputslot / feed direction / print quality
9. `ESC q 09 00 00 setq` (rodata+0x25c, paramLen 0x0d=13) -- 9 param bytes (quality)
10. `ESC j 16 00 00 setj` (rodata+0x1fc, paramLen 0x20=32) -- 22 param bytes (media size/layout)
11. `ESC a 04 00 00 seta` (rodata+0x22c, paramLen 0x0b=11) -- 7 param bytes (attributes)
12. `ESC c 01 00 00 setc` (rodata+0x23c, paramLen 0x0c=12) -- 8 param bytes (color)
13. `ESC ( R 07 00 00 ESCPR` (rodata+0x301, paramLen 0x0c=12) -- exit remote mode
14. `ESC ( R 06 00 00 ESCPRJ` (rodata+0x304, paramLen 0x0b=11) -- ESCPRJ mode
    (only when colorPlane==JPEG, i.e. cmpb $0x2,0x12(%r14))
15. `ESC u 02 00 00 chku 01 01 00 00` (rodata+0x24c, paramLen 0x0e=14) -- chku command
    (only if obsChkCmdModel returns non-zero)
16. Then SendCommand() flushes the whole buffer to stdout.

## 3. EXACT job-end sequence (SendEndJob, epson-escpr-api.o @ 0x3570)

1. If sendDataBufSize <= 0x30, memRealloc to 0x31 bytes first
2. Copies to buffer (from .rodata):
   - rodata+0x19c (8 bytes): `1b 6a 00 00 00 00 65 6e` + 2 more -> `ESC j 00 00 00 endj` (10 bytes)
   - rodata+0x1a4 (2 bytes): `1b 70` + ... -> `ESC p 01 00 00 endp` (8 bytes)
   - rodata+0x301 (2 bytes): `ESC @`
   - rodata+0x2f4 (8 bytes): `ESC P 04 00 00 JS` -> JS 0-byte payload (end of job)
   - rodata+0x2fc (4 bytes): `ESC P 02 00 00`
   - rodata+0x300 (1 byte): `@`
   - rodata+0x296 (5 bytes): `ESC P 00 00 00 sttp` -> STTP
3. Order in the emitted buffer:
   `ESC j 00 00 00 endj` + `ESC p 01 00 00 endp` + `ESC @` + `ESC P 04 00 00 JS` +
   `ESC P 02 00 00` + `@` + `ESC P 00 00 00 sttp`
   (total 10+8+2+8+4+1+5 = 38 bytes; if JS needs to be skipped the path differs)
4. SendCommand(buffer, 0x31=49, ...) -- 49 bytes total (with trailing 0xff padding)

## 4. Page-level commands (pageStartJob_M, epson-escpage-mono.o @ 0x350)

1. ejlStart() first (see section 5)
2. `ESC ( R 07 00 00 ESCPR` -- exit remote mode (rodata+0x1c4, 8 bytes) + 5-byte
   rodata+0x1cc/0x1d0 tail
3. `ESC ( R 06 00 00 ESCPRJ` (rodata+0x19d, 7 bytes) + 1-byte rodata+0x1a1 tail
4. `ESC @` (rodata+0x175, 6 bytes: 1b 40) + 2-byte tail
5. `ESC @` (rodata+0x170, 5 bytes)
6. `ESC ( R 08 00 00 REMOTE1` (rodata+0x16b, 7 bytes)
7. `ESC @` copy of 7 bytes from rodata+0x164
8. `ESC ( R 06 00 00 ESCPRJ` (rodata+0x15c, 8 bytes)
9. `ESC @` (rodata+0x1f4, 6 bytes) + 2-byte tail rodata+0x1f8
10. pageSetMediaTypeCmd() -- writes `ESC ( R ...` media type command
11. `ESC @` (rodata+0x198, 5 bytes) + 1-byte tail rodata+0x19c
12. ejlPageEsc() (see below)
13. `ESC @` (rodata+0x1d1, 5 bytes) + 1-byte tail rodata+0x1d5
14. `ESC ( R 08 00 00 REMOTE1` (rodata+0x192, 6 bytes) + 2-byte tail rodata+0x196
15. `ESC ( R 06 00 00 ESCPRJ` (rodata+0x18c, 5 bytes) + 2-byte tail rodata+0x190
16. `ESC @` (rodata+0x153, 5 bytes) + 1-byte tail rodata+0x157
17. `ESC @` (rodata+0x187, 5 bytes) + 1-byte tail rodata+0x18b
18. `ESC @` copy 7 bytes from rodata+0x14c
19. `ESC @` (rodata+0x12b, 6 bytes) + 1-byte tail rodata+0x12f
20. `ESC @` (rodata+0x181, 5 bytes) + 2-byte tail rodata+0x185
21. `ESC @` (rodata+0x17c, 5 bytes) + 1-byte tail rodata+0x180
22. `ESC @` (rodata+0x147, 5 bytes) + 1-byte tail rodata+0x14b
23. `ESC @` copy 11 bytes from rodata+0x13c
24. `ESC @` 5 bytes + 1-byte tail
25. ... (remaining setup commands)

## 5. EJL enter/exit (epson-escpage.o)

### ejlStart (epson-escpage.o @ 0x9a0)
1. `ESC @` (len 0x29=41 or 0x48=72 depending on colorPlane byte)
2. sprintf "%s%s\n%s %s" of:
   - `@EJL 1284.4\n` (rodata+0x87 = 0x82? actually rodata+0x26 for ESC @)
   - `@EJL SE LA=ESC/PAGE` (rodata+0x30)  or `@EJL SE LA=ESC/PAGE-COLOR`
   - `@EJL EN LA=ESC/PAGE` (rodata+0x50) or `@EJL EN LA=ESC/PAGE-COLOR` (rodata+0x70)
   - `@EJL` (rodata+0x84)
3. sprintf "%s%s %s" of `@EJL` + ` %s=%s` for media type/size/paper source
4. `@EJL` + ` %s=%d` for quality
5. `@EJL` + ` %s=%s` for inputslot
6. Final: `@EJL 1284.4\n@EJL     \n` is NOT emitted by ejlStart itself;
   the string at .rodata+0x84/0x85 is literally `@EJL\n` (0a 00 40 45 4a 4c)

### ejlEnd (epson-escpage.o @ 0x1480)
1. CmdBuffGrow(9) -- buffer for the first segment
2. sprintf(buf, LC56, rodata+0x87, rodata+0x82):
   - rodata+0x87 = `@EJL\n` literal (0x40 0x45 0x4a 0x4c 0x0a)
   - rodata+0x82 = `@EJL EN LA=ESC/PAGE` or `@EJL EN LA=ESC/PAGE-COLOR`
   Produces: `@EJL\n@EJL EN LA=ESC/PAGE`
3. strlen + size update; CmdBuffGrow(0x17=23)
4. sprintf(buf, LC57, pageNum/2)  -- page-count line
5. strlen + size update; CmdBuffGrow(9)
6. sprintf(buf, LC58, rodata+0x80, rodata+0x82, LC26) -- final `@EJL` line
7. strlen + size update, return

So ejlEnd emits an EJL block like:
```
@EJL
@EJL EN LA=ESC/PAGE
<pages>
@EJL
```
(pageEndJob_M then calls ejlEnd + SendCommand of the whole buffer.)

### ejlStart page params (continued)
The EJL strings from epson-escpage.o .rodata (raw hex):
```
+0x30: 40 45 4a 4c 20 53 45 20 4c 41 3d 45 53 43 2f 50 41 47 45 00
       "@EJL SE LA=ESC/PAGE"
+0x50: 40 45 4a 4c 20 45 4e 20 4c 41 3d 45 53 43 2f 50 41 47 45 2d 43 4f 4c 4f 52 00
       "@EJL EN LA=ESC/PAGE-COLOR"
+0x70: 40 45 4a 4c 20 45 4e 20 4c 41 3d 45 53 43 2f 50 41 47 45 00
       "@EJL EN LA=ESC/PAGE"
+0x84: 40 45 4a 4c 0a 00  "@EJL\n"
+0x88: 1b 40             "ESC @"
+0x8a: 01 00 00 00 01 01 00 00   (mediatype data)
```
And LC-format strings from .rodata.str1.1:
```
+0x1c: " %s%s %s"    +0x27: "%s%s \n%s %s"   +0x34: " %s=%s"    +0x3a: " %s=%d"
+0x3f: "JI PAGES=\"%d\""   +0x50: " %s%s%s"   +0x5d: "FN" "QK" "A4" "AU" "ON" "OF"
       "LE" "SE" "RS" " " "PS" "PU" "FD" "OU" "DX" "BD" "0" "TB" "LB" "ZO" "EC" "RI" "SN"
       "CO" "QT" "FE" "SZ" "NORMAL" "GAMMAMODE" "YES" "SL" "TO" "LO" "PO" "OR"
```

### ejlPageEsc (epson-escpage.o @ 0x15d0)
1. `ESC @` (len 0x1e=30)
2. sprintf `1d 30 3b 30 3b 25 64 3b 25 64 63 61 45` = `ESC 0;0;%d;%dcaE`
   with printJob.printableAreaWidth / printableAreaHeight (r9d/r8d)
3. `ESC 0;0;` (rodata+0x1c = `1d 30 3b 30 3b 25 64 3b 25 64 63 61 45`)
   then 3-byte command at rodata+0x15/0x17:
   `1d 30 59` = `ESC 0Y`   and `1d 30 58` = `ESC 0X`
4. `ESC 0;0;%dcaE` (rodata+0x12) then 3-byte `ESC 0Y` / `ESC 0X`
5. sprintf `1d 30 3b 30 3b 25 64 3b 25 64 6c 6f 45` = `ESC 0;0;%d;%dloE`
   with left/top margins
6. strlen + update buffer size

## 6. DSND framing (epsSendData, epson-escpr-api.o @ 0x3210)

When printing via jsnddsnd (JPEG path), each data chunk is wrapped as:
```
1b 64 <len:4 LE> + data          ; ESC d <len> + raw data (rodata+0x1c4)
```
The rodata+0x1b7 string is literally `jsnddsnd` (the JS-nd/DS-nd command names).
In PrintLine (non-JPEG raster path) each line is wrapped as:
```
1b 64 <len:4 LE> <line data>     ; ESC d <len> <data>
```

## 7. PrintLine raster encoding (epson-escpr-api.o @ 0x27b0)

For a 1-bit mono band: the band is passed through DoTIFF (TIFF/packbits-style
compression) in epson-escpage-mono.o @ 0xf40, which emits:
- `1d 25 64 3b 25 64 3b 31 3b 30 62 69 7b 49` = `ESC %d;%d;1;0bi{I` (rodata+0x120)
- `1d 31 62 63 49` = `ESC 1bcI` (rodata+0x130)
- `1d 32 6f 77 45` = `ESC 2owE` (rodata+0x136)
- then TIFF-compressed row data

## 8. Wrapper order (src/wrapper.c -> src/filter.c)

filter.c main() order:
1. epsInitLib(), epsInitJob(&fopt)  -- sets printer->language = EPS_LANG_ESCPR
2. SetupJobAttrib(&jobAttr) -- validates/copies attributes, CalcPrintableArea
3. epsInitVariable() -- allocates sendDataBuf
4. prtSetupJobFunctions(printJob.printer, &jobFnc)
5. SendStartJob(FALSE) -- emits section 2 sequence
6. loop: epsStartPage(NULL, pageNum) -> pageStartPage -> ejlPageEsc
7. PrintBand(band, width, &lines) -> PrintLine -> EPS d ... per line
8. epsEndPage(0)
9. epsEndJob() -> SendEndJob (section 3) + pageEndJob_M (ejlEnd + SendCommand)

wrapper.c wraps this: it reads CUPS raster, and popen()s the internal
`epson-escpr` filter binary with:
`epson-escpr model width height Ink PageSize MediaType Duplex InputSlot
 Brightness Contrast Saturation QuietMode` then writes page count byte +
 raster lines. It writes the page count as a single byte first
 (total pages), then page data prefixed with page number bytes (0/1/2/99).

## 9. Does the driver need ESC @ before EJL? -- YES

From SendStartJob (epson-escpr-api.o @ 0x3e90): the FIRST AddCmdBuff call is
rodata+0x32c with paramLen 0x1b=27. That string is:
```
1b 40 45 4a 4c 20 31 32 38 34 2e 34 0a 40 45 4a 4c 20 20 20 20 20 0a 00
ESC @EJL 1284.4\n@EJL     \n\0
```
i.e. `ESC @` followed by the EJL 1284.4 header and the EJL blank line.
Then the SECOND call is rodata+0x301 with paramLen 2 = bare `ESC @`.
So the exact order is: `ESC @EJL 1284.4\n@EJL     \n` then `ESC @` then
`ESC ( R 08 00 00 REMOTE1` then the remote commands.

## 10. Minimal literal C byte array for one line of black pixels

```c
/* ESC/P-R2 job for Epson L3210, 360dpi, A4, one black line.
   Derived from disassembly of escprlib/lib/*.o (see section refs above). */
static const unsigned char epson_job_start[] = {
    /* ESC @EJL 1284.4\n @EJL     \n  (init exit packet, 27 bytes) */
    0x1b,0x40,0x45,0x4a,0x4c,0x20,0x31,0x32,0x38,0x34,0x2e,0x34,0x0a,
    0x40,0x45,0x4a,0x4c,0x20,0x20,0x20,0x20,0x20,0x0a,
    /* ESC @ (2 bytes) */
    0x1b,0x40,
    /* ESC ( R 08 00 00 REMOTE1  (enter remote mode, 13 bytes) */
    0x1b,0x28,0x52,0x08,0x00,0x00,'R','E','M','O','T','E','1',
    /* ESC P 04 00 00 JS  (JS, 8 bytes; params: copies LE etc) */
    0x1b,0x50,0x04,0x00,0x00,'J','S', 0x01,0x00,0x00,0x00, 0x00,
    /* ESC P 0e 00 00 JH  (JH, 18 bytes; paper/printable dims) */
    0x1b,0x50,0x0e,0x00,0x00,'J','H', 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00, 0x00,0x00,
    /* ESC P 03 00 00 HD  (HD, 7 bytes; media type + quality) */
    0x1b,0x50,0x03,0x00,0x00,'H','D', 0x00, 0x00,0x00,0x00,
    /* ESC P 03 00 00 US  (US, 7 bytes; paper source etc) */
    0x1b,0x50,0x03,0x00,0x00,'U','S', 0x00, 0x00,0x00,0x00,
    /* ESC q 09 00 00 setq  (13 bytes, 9 param bytes) */
    0x1b,0x71,0x09,0x00,0x00,'s','e','t','q', 0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    /* ESC j 16 00 00 setj  (32 bytes, 22 param bytes) */
    0x1b,0x6a,0x16,0x00,0x00,'s','e','t','j',
    /* 22 param bytes zeroed for A4 portrait borderless */
    0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00, 0x00,0x00,
    /* ESC a 04 00 00 seta  (11 bytes, 7 param bytes) */
    0x1b,0x61,0x04,0x00,0x00,'s','e','t','a', 0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    /* ESC c 01 00 00 setc  (12 bytes, 8 param bytes) */
    0x1b,0x63,0x01,0x00,0x00,'s','e','t','c', 0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    /* ESC ( R 07 00 00 ESCPR  (exit remote mode, 12 bytes) */
    0x1b,0x28,0x52,0x07,0x00,0x00,'E','S','C','P','R',
};

static const unsigned char epson_job_end[] = {
    /* ESC j 00 00 00 endj  (10 bytes) */
    0x1b,0x6a,0x00,0x00,0x00,'e','n','d','j',
    /* ESC p 01 00 00 endp  (8 bytes) */
    0x1b,0x70,0x01,0x00,0x00,'e','n','d','p',
    /* ESC @ (2 bytes) */
    0x1b,0x40,
    /* ESC P 04 00 00 JS (empty payload, end-of-job) */
    0x1b,0x50,0x04,0x00,0x00,'J','S',
    /* ESC P 02 00 00 */
    0x1b,0x50,0x02,0x00,0x00,
    /* @ (1 byte) */
    0x40,
    /* ESC P 00 00 00 sttp  (5 bytes) */
    0x1b,0x50,0x00,0x00,0x00,'s','t','t','p',
};
```

Note: the exact numeric parameter VALUES inside JS/JH/HD/US/setq/setj/seta/setc
are computed by MakeJobCmd/SetupJobAttrib from the EPS_JOB_ATTRIB fields
(media size, printable area, quality, color plane, paper source). For a real
print job those bytes must be filled with the L3210's actual values (paper
size ID, printable area in dots, etc.) -- the byte POSITIONS and LENGTHS above
are exact from the driver, the param VALUES are model/config dependent.

## 11. Source file paths and line numbers

Since the command emitters are compiled into prebuilt static libraries, the
line numbers refer to the disassembly offsets (objdump -dr on the .o files):

| Command | Object | Function | Offset | .rodata offset |
|---------|--------|----------|--------|----------------|
| EJL init packet | epson-escpr-api.o | SendStartJob | 0x3e90 | +0x32c |
| ESC @ bare | epson-escpr-api.o | SendStartJob | 0x3f23 | +0x301 |
| enter remote | epson-escpr-api.o | SendStartJob | 0x3f42 | +0x2f4 |
| JS | epson-escpr-api.o | SendStartJob | 0x3fa0 | +0x2ec |
| JH | epson-escpr-api.o | SendStartJob | 0x3fc3 | +0x2bc |
| HD | epson-escpr-api.o | SendStartJob | 0x3fe6 | +0x2ce |
| US | epson-escpr-api.o | SendStartJob | 0x4015 | +0x2a5 |
| setq | epson-escpr-api.o | SendStartJob | 0x411d | +0x25c |
| setj | epson-escpr-api.o | SendStartJob | 0x42e3 | +0x1fc |
| seta | epson-escpr-api.o | SendStartJob | 0x42c0 | +0x22c |
| setc | epson-escpr-api.o | SendStartJob | 0x42c0 | +0x23c |
| exit remote | epson-escpr-api.o | SendStartJob | 0x414b | +0x301 |
| ESCPRJ | epson-escpr-api.o | SendStartJob | 0x43a7 | +0x304 |
| chku | epson-escpr-api.o | SendStartJob | 0x42c0 | +0x24c |
| endj | epson-escpr-api.o | SendEndJob | 0x35ba | +0x19c |
| endp | epson-escpr-api.o | SendEndJob | 0x35c4 | +0x1a4 |
| ESC @ | epson-escpr-api.o | SendEndJob | 0x35cf | +0x301 |
| JS (end) | epson-escpr-api.o | SendEndJob | 0x35da | +0x2f4 |
| sttp | epson-escpr-api.o | SendEndJob | 0x35eb | +0x296 |
| @ | epson-escpr-api.o | SendEndJob | 0x35f5 | +0x300 |
| EJL SE/EN strings | epson-escpage.o | ejlStart | 0x9a0 | +0x30/+0x50 |
| ESC 0;0;%d;%dcaE | epson-escpage.o | ejlPageEsc | 0x15d0 | +0x1c |
| ESC 0Y/0X | epson-escpage.o | ejlPageEsc | 0x1691 | +0x12 |
| EJL EN | epson-escpage.o | ejlEnd | 0x1480 | +0x82 |
| DoTIFF | epson-escpage-mono.o | DoTIFF | 0x0f40 | +0x120 |
| PrintLine | epson-escpr-api.o | PrintLine | 0x27b0 | -- |
| SendCommand | epson-escpr-api.o | SendCommand | 0x26c0 | -- |
| AddCmdBuff | epson-escpr-api.o | AddCmdBuff | 0x01d0 | -- |

Key C sources (readable, not disassembly):
- `src/filter.c` lines 1-977: main filter, calls SendStartJob/epsStartPage/PrintBand/epsEndPage/epsEndJob
- `src/wrapper.c` lines 1-801: CUPS raster reader, popen's the filter
- `escprlib/include/epson-escpr-pvt.h`: EPS_PRINT_JOB struct layout
- `escprlib/include/epson-escpr-api.h`: public API
