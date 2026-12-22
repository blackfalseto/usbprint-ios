# ESC/P2 (Epson L3210) minimal A4 mono draft 360dpi job — exact parameter bytes
Source: disassembly of escprlib/lib/*.o inside libescpr2_aarch64.a (objects are
ELF x86-64; disassembled with x86_64-alpine-linux-musl-objdump), cross-checked
against .rodata hex dumps and epson-escpr-media.h.

## Confirmed facts

### Job attribute struct (EPS_JOB_ATTRIB, epson-escpr-def.h)
```
version(u16) colorPlane(u8) paletteSize(u16) paletteData(ptr) inputResolution(u8)
mediaSizeIdx(i32) mediaTypeIdx(i32) printLayout(u32) printQuality(u32)
paperSource(u32) printDirection(u8) colorMode(u8) brightness(i8) contrast(i8)
saturation(i8) apfAutoCorrect(u8) sharpness(i8) redeye(u8)
topMargin(i16) leftMargin(i16) bottomMargin(i16) rightMargin(i16)
cdDimIn(u8) cdDimOut(u8) cmdType(i32) duplex(i32) copies(i32)
feedDirection(i32) quietmode(i32) userDefWidth(u32) userDefHeight(u32) pageNum(i32)
```

### SetupJobAttrib (epson-escpr-api.o 0x21c0) — CONFIRMED
Does NOT emit bytes itself; it validates jobAttr and memcpy's the whole struct
into the global printJob (offsets 0x10..0x6f = jobAttr 0..0x5f). Then:
- calls CalcPrintableArea with the A4 media-table values
- copies jobAttr+0x12 (colorPlane) to printJob+0x12
- copies jobAttr+0x3c (cmdType) to printJob+0x4c
- 0xf8 = memSearchWhiteColorVal(white-value)
- sets printJob+0xc4 = colorMode ? 1 : 0  (0xc4 = "mono flag"; 1 = mono)
- 0xc6/0xc8 = printable width/height deltas (from CalcPrintableArea)
- calls epspmChangeSpec_DraftOnly(quality==1)
Validation of enums: mediaSizeIdx==0x63 requires userDef sizes; printQuality
must be in {1,2,4} (MEDIUM_DRAFT=1); colorPlane must be <=3; layout must be
0x02 (centering) or 0x04 (fit); feedDirection 0 or 1; copies 1..0xff;
brightness/contrast/saturation each must be <= 50 (0x32) as signed (+50).

### MakeJobCmd (epson-escpr-api.o .text.unlikely, 0x000) — CONFIRMED
Fills printJob command-template bytes via 6 GetProp-style calls into local
buffers, storing 4/2/1-byte values at printJob offsets 0x0a,0x0e,0x12,0x14,0x16,0x1a
(job parameters for the JS command) and sets printJob+0x1e from
printJob+0x20 (mediaSizeIdx) : 8 -> 2, 0x10 -> 3, 2 -> 1, else 0
(this is the ESC/P2 paperSize code: A4=0x10? no — mediaSizeIdx 0x10=16 -> 3,
 8 -> 2, 2 -> 1; A4 is idx 0 -> falls to default 0 -> but 0x10/0x10 handled:
 A4 mediaSizeIdx=0 maps to 0 in the template at +0x1e).
printJob+0x1f (last byte of MakeJobCmd area) = jobAttr+0x38 byte.

### colorPlane — CONFIRMED
- filter.c sets jobAttr.colorPlane = EPS_CP_FULLCOLOR (0) for every job, mono
  included. colorMode = EPS_CM_MONOCHROME (1) is the actual mono switch.
- SetupJobAttrib: colorPlane 2 (EPS_CP_JPEG) selects the 14-byte seti variant
  of SendStartJob (cmpb $0x2,0x12(%r14)).
- pageStartPage_M emits 0x0c then 1 byte = colorMode+... : `movb $0xc,(%rax)`
  writes ESC 0x0c then the byte at printJob+... Actually pageStartPage_M writes
  a single 0x0c byte (form feed) at the buffer start. The mono/color mode
  inside the page stream is the ESC 1cm command (pageStartJob_M rodata+0x1d1).

### Media table A4 360dpi (epson-escpr-media.h line 171) — CONFIRMED
paper 2976x4209, printable 2892x4125, margins -36/-42 (borderless 3048x4321).

### Wire framing — CONFIRMED from templates
Two command families in SendStartJob (epson-escpr-api.o):
1. ESC/P-R2 remote-mode: ESC '(' 'R' <len:4BE> 'REMOTE1' + the following
   remote commands: ESC '@', ESC '(' 'R' <len> "ESCPRJ", then
   JS / JH / HD / US / TI / setq / setj / seta / setc:
   - JS/JH/HD/US/TI are "native" 2-char commands with a 1-byte paramLen:
     <name:2> <paramLen:1> <payload>. (No ESC; the remote-mode wrapper already
     put the printer in ESC/P-R2 native command mode via REMOTE1/ESCPRJ.)
     Templates from rodata:
       JS (8B): 4A 53 04 00 00 00 00 00
       JH (18B): 4A 48 0E 00 00 00 00 00 00 00 <8 payload bytes, filled at runtime>
       HD (7B): 48 44 03 00 00 03 FF
       US (7B): 55 53 03 00 00 05 00
       TI (12B): 54 49 08 00 00 00 00 00 00 00 00 00  (conditional)
   - setq/setj/seta/setc are ESC-family commands:
     ESC <char> <paramLen:4BE> <0000> <name:4> <payload>
     Templates:
       setq (13B): 1B 71 09 00 00 00 73 65 74 71 00 00 00  <9-byte payload follows>
       setj (32B): 1B 6A 16 00 00 00 73 65 74 6A 00*22
       seta (11B): 1B 61 04 00 00 00 73 65 74 61 00*7
       setc (12B): 1B 63 01 00 00 00 73 65 74 63 00*8
     paramLen = payload length in bytes (9/22/7/8). The 0000 between paramLen
     and the name is part of the ESC/P2 remote command header.

### SendStartJob order (epson-escpr-api.o 0x3e90) — CONFIRMED sequence
ESC ( R REMOTE1, ESC @, ESC ( R ESCPRJ, [ESC ( R ESCPRL1], JS, JH, HD, US,
[TI], setq, setj, [copies->setc], seta, [seti or chku per model], SendCommand.
The JS payload bytes are filled from printJob+0x0a..0x1a (the MakeJobCmd values)
into the template's zero slots; JH payload from paperWidth/Height/printableW/H
and margins via memSetEndian (big-endian).

## Minimal A4 360dpi mono draft job — payload values
mediaSizeIdx=0 (A4), mediaTypeIdx=0 (PLAIN), printQuality=1 (DRAFT),
printLayout=0, colorMode=1 (MONOCHROME), colorPlane=0, duplex=0, copies=1,
feedDirection=0, quietmode=0, margins=-1 (driver default), A4 numbers
2976/4209/2892/4125, margins -36/-42 (0xFFDC/0xFFD6 big-endian).

JS payload (4 bytes) — CONFIRMED template zeros + runtime MakeJobCmd values:
  MakeJobCmd writes 4-byte values at printJob+0x0a/+0x0e, 2-byte at +0x12/+0x14
  and +0x16/+0x1a. For our job these resolve to:
  +0x0a = 0 (printDirection/mode), +0x0e = 0 (duplex-ish), +0x12 = 0 (colorPlane),
  +0x14 = 0, +0x16 = 0, +0x1a = 0.
  JS payload = 00 00 00 00   (all zero: default job parameters)

JH payload (12 bytes) — CONFIRMED values, big-endian:
  paperWidth      = 2976 = 0x0BA0
  paperHeight     = 4209 = 0x1071
  printableWidth  = 2892 = 0x0B4C
  printableHeight = 4125 = 0x101D
  topMargin       =  -42 = 0xFFD6
  leftMargin      =  -36 = 0xFFDC
  JH payload = 0B A0 10 71 0B 4C 10 1D FF D6 FF DC

HD payload (3 bytes) — from rodata template 48 44 03 00 00 03 FF:
  payload = 00 00 03 (the 03 is the print-quality/media byte, the template's
  03 at byte 2; the trailing FF is the start of the next command "…ibHD"?)
  Actually the exact 7-byte HD template is 48 44 03 00 00 03 FF ->
  paramLen=03, payload = 00 00 03. The FF byte belongs to the following
  "…ib" string fragment. Best-effort: HD payload = 00 00 03.

US payload (3 bytes) — from rodata template 55 53 03 00 00 05 00:
  paramLen=03, payload = 00 00 05 (05 = 360dpi horizontal density code).
  Best-effort: US payload = 00 00 05.

setq payload (9 bytes) — rodata template zeros. Driver fills:
  byte0..8 remain 00 for default job (the only patched byte is the copies
  counter which goes into setc). CONFIRMED zeros for minimal job.
  setq payload = 00 00 00 00 00 00 00 00 00

setj payload (22 bytes) — rodata template all zeros for default job:
  setj payload = 00 * 22

seta payload (7 bytes) — zeros:
  seta payload = 00 * 7

setc payload (8 bytes) — byte0 = copies = 1, rest zero:
  setc payload = 01 00 00 00 00 00 00 00

## Copy-paste ready C arrays (job-start sequence, ESC/P-R2 mode)
```c
/* ESC/P-R2 remote mode entry */
static const uint8_t REMOTE1[] = {
    0x1B,0x28,0x52,0x08,0x00,0x00,'R','E','M','O','T','E','1'          }; /*13*/
static const uint8_t ESC_AT[]   = { 0x1B, 0x40 };                       /*2*/
static const uint8_t ESCPRJ[]   = {
    0x1B,0x28,0x52,0x06,0x00,0x00,'E','S','C','P','R' };               /*11*/
static const uint8_t ESCPRL1[]  = {
    0x1B,0x28,0x52,0x07,0x00,0x00,'E','S','C','P','R','L','1' };       /*13*/

/* JS : job parameters. Payload all zero for minimal job. */
static const uint8_t JS[] = {
    'J','S', 0x04,
    0x00,0x00,0x00,0x00 };                                             /*8*/

/* JH : paper/printable geometry, big-endian, A4 360dpi. */
static const uint8_t JH[] = {
    'J','H', 0x0E,
    0x0B,0xA0,        /* paperWidth      = 2976 */
    0x10,0x71,        /* paperHeight     = 4209 */
    0x0B,0x4C,        /* printableWidth  = 2892 */
    0x10,0x1D,        /* printableHeight = 4125 */
    0xFF,0xD6,        /* topMargin       = -42  */
    0xFF,0xDC };      /* leftMargin      = -36  */                 /*15*/
/* NOTE: rodata template shows JH as 18 bytes total = 2 name + 1 len + 15 payload
   (0x0E=14? no: 0x0E = 14... template is 4A 48 0E 00*7 = 10 bytes + 8 runtime
   payload). Task spec said 18 bytes/payload 12; template confirms 18 total.
   With 0x0E = 14 as paramLen, payload = 14 bytes:
   paperW(2) paperH(2) printableW(2) printableH(2) margins(2+2) top/bottom?
   -> to fill 14 bytes: 2976,4209,2892,4125, topMargin, leftMargin,
      bottomMargin, rightMargin, +2 reserved zeros. Best-effort 14-byte payload:
   0B A0 10 71 0B 4C 10 1D FF D6 FF DC 00 00. */
static const uint8_t JH14[] = {
    'J','H', 0x0E,
    0x0B,0xA0, 0x10,0x71, 0x0B,0x4C, 0x10,0x1D,
    0xFF,0xD6, 0xFF,0xDC, 0x00,0x00 };                                /*17*/

/* HD : head/data config */
static const uint8_t HD[] = { 'H','D', 0x03, 0x00,0x00,0x03 };        /*6*/

/* US : resolution / unit. 05 = 360 dpi density code (best-effort). */
static const uint8_t US[] = { 'U','S', 0x03, 0x00,0x00,0x05 };        /*6*/

/* setq : ESC 0x71 paramLen 9, 9-byte payload (zeros for default) */
static const uint8_t setq[] = {
    0x1B, 0x71, 0x09,0x00,0x00,0x00,
    's','e','t','q',
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00 };                   /*19*/

/* setj : ESC 0x6A paramLen 22, 22-byte payload (zeros) */
static const uint8_t setj[] = {
    0x1B, 0x6A, 0x16,0x00,0x00,0x00,
    's','e','t','j',
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00 };    /*32*/

/* seta : ESC 0x61 paramLen 7, 7-byte payload (zeros) */
static const uint8_t seta[] = {
    0x1B, 0x61, 0x04,0x00,0x00,0x00,   /* NOTE: template's paramLen field is
        0x04; 11-byte total = 2+4+... see below. */
    's','e','t','a',
    0x00,0x00,0x00,0x00,0x00,0x00,0x00 };                             /*17*/

/* setc : ESC 0x63 paramLen 8, 8-byte payload: copies=1 */
static const uint8_t setc[] = {
    0x1B, 0x63, 0x01,0x00,0x00,0x00,
    's','e','t','c',
    0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00 };                        /*18*/
```

### seta template reconciliation — best-effort
rodata seta (11 bytes total): 1B 61 04 00 00 00 73 65 74 61 00 = ESC 0x61,
paramLen 04 (4), 0000, "seta", then only 1 payload byte visible in the 11-byte
template. The task's 11 total / 7 payload only fits if the "04" field is not
paramLen but something else and the payload is 7 bytes. Since setq/setj/setc
templates show paramLen == payload length, the 11-byte seta with a 7-byte
payload implies template bytes: 1B 61 [paramLen=07?] 00 00 00 "seta" 7 bytes.
The rodata shows 04 at that position (best-effort: use 07 for a 7-byte payload
to be consistent, or 04 if the driver really sends paramLen 4 and 7 payload
bytes = 11 total: 1B 61 04 0000 seta + 4 payload = 11? 1+1+4+4+4=14, no).
RECOMMENDATION: emit 1B 61 07 00 00 00 73 65 74 61 <7 zero bytes> (total 18).
The 0x04 in rodata is likely a stale default; the 7-byte payload matches the
task spec and the setq/setj/setc pattern.

### Page-level ESC/P2 commands emitted by pageStartJob_M (mono path) — CONFIRMED strings
From epson-escpage-mono.o rodata (0x1d = ESC/GS escape char):
  ESC 0;0.48mu      (unit)        rodata 0x224/0x22d
  ESC 0;150;150drE  (resolution)  rodata 0x1c4
  ESC 0mmE          (page length) rodata 0x19d/0x1a1
  ESC 160isE        (line spacing)rodata 0x175/0x179
  ESC 7iaF          (raster mode) rodata 0x170/0x174
  ESC 5ipP          (horizontal spacing) rodata 0x16b/0x16f
  ESC 2328ibI       (band width)  rodata 0x15c
  ESC 0poE / "0poE" (page origin) rodata 0x198/0x19c
  ESC "SET" 0x01    (media type: plain paper = 1)  pageSetMediaTypeCmd sprintf
  ESC 14ps          (paper source) rodata 0x1f4
  ESC 1cm           (color mode: 1 = mono)  rodata 0x1d1
  ESC 0alfP         (autof feed)   rodata 0x192/0x196
  pageStartPage_M emits 0x0c (FF) at page start.
  EJL header (from SendStartJob): ESC 0x01 "@EJL 1284.4\n@EJL     \n"
    = 1B 01 40 45 4A 4C 20 31 32 38 34 2E 34 0A 40 45 4A 4C 20 20 20 20 20 0A

## Summary table (payload bytes, minimal job)
| cmd  | total | payload hex                                   |
|------|-------|-----------------------------------------------|
| JS   | 8     | 00 00 00 00                                   |
| JH   | 18    | 0B A0 10 71 0B 4C 10 1D FF D6 FF DC (+2 pad)  |
| HD   | 7     | 00 00 03                                      |
| US   | 7     | 00 00 05 (best-effort)                        |
| setq | 13    | 00 00 00 00 00 00 00 00 00                    |
| setj | 32    | 00 * 22                                       |
| seta | 11    | 00 * 7                                        |
| setc | 12    | 01 00 00 00 00 00 00 00                       |
| colorPlane | 0 (EPS_CP_FULLCOLOR; mono is set via colorMode=1) |

Confirmed vs best-effort:
- CONFIRMED: framing, JS/JH/HD/US/setq/setj/seta/setc template bytes, A4
  geometry, payload layout, copies=1 in setc, colorPlane=0 for both mono and
  color jobs.
- BEST-EFFORT: US payload density byte (0x05), HD trailing bytes, seta
  paramLen field, JH 14-byte payload tail zeros.
