// usbprint core - ESC/P-R2 printer engine for Epson L3210
// Byte sequence extracted from Epson's official epson-inkjet-printer-escpr2
// driver (disassembly, see docs/escpr2-params.md). Confirmed + best-effort
// values marked in comments.
//
// Build on iOS (roothide):
//   cc -O2 -std=gnu11 -I/usr/include/libusb-1.0 -o usbprint usbprint.c /usr/lib/libusb-1.0.a \
//       -framework IOKit -framework CoreFoundation -framework Security -lobjc
//   ldid -S../../tools/entitlements.plist ./usbprint

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>

#include <libusb-1.0/libusb.h>

#define EPSON_VID 0x04B8
#define L3210_PID 0x1188

#define USB_CLASS_PRINTER 7

typedef struct {
    libusb_context *ctx;
    libusb_device_handle *handle;
    unsigned char endpoint_out;
    unsigned char endpoint_in;
    int interface;
} printer_t;

static printer_t g_printer;

// ---------- device discovery ----------

int printer_open(printer_t *printer)
{
    memset(printer, 0, sizeof(*printer));
    printer->interface = -1;

    if (libusb_init(&printer->ctx) < 0) {
        fprintf(stderr, "libusb_init failed\n");
        return -1;
    }

    libusb_device **list = NULL;
    ssize_t count = libusb_get_device_list(printer->ctx, &list);
    if (count < 0) {
        libusb_exit(printer->ctx);
        return -1;
    }

    libusb_device *found = NULL;
    for (ssize_t i = 0; i < count; i++) {
        struct libusb_device_descriptor desc;
        if (libusb_get_device_descriptor(list[i], &desc) != 0)
            continue;
        if (desc.bDeviceClass == USB_CLASS_PRINTER || desc.idVendor == EPSON_VID) {
            found = list[i];
            break;
        }
    }

    if (!found) {
        fprintf(stderr, "no USB printer found\n");
        libusb_free_device_list(list, 1);
        libusb_exit(printer->ctx);
        return -1;
    }

    struct libusb_device_descriptor desc;
    libusb_get_device_descriptor(found, &desc);
    printf("found printer: VID=%04x PID=%04x\n", desc.idVendor, desc.idProduct);

    if (libusb_open(found, &printer->handle) != 0) {
        fprintf(stderr, "libusb_open failed\n");
        libusb_free_device_list(list, 1);
        libusb_exit(printer->ctx);
        return -1;
    }

    libusb_kernel_driver_active(printer->handle, 0);
    if (libusb_claim_interface(printer->handle, 0) != 0) {
        fprintf(stderr, "claim_interface 0 failed\n");
        libusb_close(printer->handle);
        libusb_free_device_list(list, 1);
        libusb_exit(printer->ctx);
        return -1;
    }
    printer->interface = 0;

    // GET_PORT_STATUS (printer class request)
    unsigned char port_status = 0;
    int rc = libusb_control_transfer(printer->handle, 0xA1, 0x01, 0, 0,
                                     &port_status, 1, 2000);
    if (rc == 1)
        printf("port status: 0x%02X\n", port_status);

    struct libusb_config_descriptor *cfg;
    libusb_get_active_config_descriptor(found, &cfg);
    const struct libusb_interface *iface = &cfg->interface[0];
    for (int a = 0; a < iface->num_altsetting; a++) {
        const struct libusb_interface_descriptor *d = &iface->altsetting[a];
        for (int e = 0; e < d->bNumEndpoints; e++) {
            const struct libusb_endpoint_descriptor *ep = &d->endpoint[e];
            if ((ep->bmAttributes & 3) == LIBUSB_TRANSFER_TYPE_BULK) {
                if (ep->bEndpointAddress & 0x80)
                    printer->endpoint_in = ep->bEndpointAddress;
                else
                    printer->endpoint_out = ep->bEndpointAddress;
            }
        }
    }
    libusb_free_config_descriptor(cfg);
    libusb_free_device_list(list, 1);

    printf("endpoints: out=0x%02x in=0x%02x\n",
           printer->endpoint_out, printer->endpoint_in);
    return 0;
}

void printer_close(printer_t *printer)
{
    if (printer->interface >= 0)
        libusb_release_interface(printer->handle, printer->interface);
    if (printer->handle)
        libusb_close(printer->handle);
    if (printer->ctx)
        libusb_exit(printer->ctx);
    printer->handle = NULL;
    printer->ctx = NULL;
}

int printer_write(printer_t *p, const unsigned char *data, size_t len)
{
    int transferred = 0;
    while (len > 0) {
        int r = libusb_bulk_transfer(p->handle, p->endpoint_out,
                                     (unsigned char *)data, (int)len,
                                     &transferred, 8000);
        if (r != 0) {
            fprintf(stderr, "bulk_transfer failed: %s\n", libusb_error_name(r));
            return -1;
        }
        data += transferred;
        len -= (size_t)transferred;
    }
    return 0;
}

// ---------- ESC/P-R2 job (values from Epson driver disassembly) ----------

// Framing notes (from docs/escpr2-params.md):
// - JS/JH/HD/US are native commands: <name:2> <paramLen:1> <payload>
// - setq/setj/seta/setc are: ESC <char> <paramLen:4BE> <0000> <name:4> <payload>
// - Remote mode: ESC ( R <len:4LE> <name>
// - EJL header: ESC 0x01 "@EJL 1284.4\n@EJL     \n"

// A4 at 360 dpi (L3210 media table): paper 2976x4209, printable 2892x4125,
// topMargin -42 (0xFFD6), leftMargin -36 (0xFFDC).

static size_t build_job(unsigned char *buf)
{
    size_t n = 0;

    // 1. EJL header (confirmed)
    {
        static const unsigned char ejl[] = {
            0x1B, 0x01,
            '@','E','J','L',' ','1','2','8','4','.','4',0x0A,
            '@','E','J','L',' ',' ',' ',' ',' ',0x0A
        };
        memcpy(buf + n, ejl, sizeof(ejl));
        n += sizeof(ejl);
    }

    // 2. Enter remote mode: ESC ( R 08 00 00 "REMOTE1" (confirmed)
    {
        static const unsigned char remote1[] = {
            0x1B,0x28,0x52,0x08,0x00,0x00,'R','E','M','O','T','E','1'
        };
        memcpy(buf + n, remote1, sizeof(remote1));
        n += sizeof(remote1);
    }

    // 3. ESC @ (confirmed)
    buf[n++] = 0x1B; buf[n++] = 0x40;

    // 4. ESC ( R 07 00 00 "ESCPRL1" (confirmed template)
    {
        static const unsigned char escprl1[] = {
            0x1B,0x28,0x52,0x07,0x00,0x00,'E','S','C','P','R','L','1'
        };
        memcpy(buf + n, escprl1, sizeof(escprl1));
        n += sizeof(escprl1);
    }

    // 5. ESC ( R 06 00 00 "ESCPRJ" (confirmed)
    {
        static const unsigned char escprj[] = {
            0x1B,0x28,0x52,0x06,0x00,0x00,'E','S','C','P','R'
        };
        memcpy(buf + n, escprj, sizeof(escprj));
        n += sizeof(escprj);
    }

    // 6. JS: native, paramLen 4, payload zeros (confirmed)
    {
        static const unsigned char js[] = {
            'J','S', 0x04, 0x00,0x00,0x00,0x00
        };
        buf[n++] = 0x1B; buf[n++] = 0x08; // ESC + total len 8
        memcpy(buf + n, js, sizeof(js));
        n += sizeof(js);
    }

    // 7. JH: native, A4 geometry big-endian (confirmed values)
    {
        static const unsigned char jh[] = {
            'J','H', 0x0E,
            0x0B,0xA0,        // paperWidth      = 2976
            0x10,0x71,        // paperHeight     = 4209
            0x0B,0x4C,        // printableWidth  = 2892
            0x10,0x1D,        // printableHeight = 4125
            0xFF,0xD6,        // topMargin       = -42
            0xFF,0xDC,        // leftMargin      = -36
            0x00,0x00         // reserved pad (best-effort)
        };
        buf[n++] = 0x1B; buf[n++] = 0x12; // ESC + total len 18
        memcpy(buf + n, jh, sizeof(jh));
        n += sizeof(jh);
    }

    // 8. HD: native, 3-byte payload (confirmed template)
    {
        static const unsigned char hd[] = {
            'H','D', 0x03, 0x00,0x00,0x03
        };
        buf[n++] = 0x1B; buf[n++] = 0x07; // ESC + total len 7
        memcpy(buf + n, hd, sizeof(hd));
        n += sizeof(hd);
    }

    // 9. US: native, 3-byte payload (best-effort density 0x05 = 360dpi)
    {
        static const unsigned char us[] = {
            'U','S', 0x03, 0x00,0x00,0x05
        };
        buf[n++] = 0x1B; buf[n++] = 0x07; // ESC + total len 7
        memcpy(buf + n, us, sizeof(us));
        n += sizeof(us);
    }

    // 10. setq: ESC 0x71 paramLen 9BE 0000 "setq" 9 zero bytes (confirmed)
    {
        static const unsigned char setq[] = {
            0x1B, 0x71, 0x09,0x00,0x00,0x00,
            's','e','t','q',
            0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00
        };
        memcpy(buf + n, setq, sizeof(setq));
        n += sizeof(setq);
    }

    // 11. setj: ESC 0x6A paramLen 22BE 0000 "setj" 22 zero bytes (confirmed)
    {
        static const unsigned char setj[] = {
            0x1B, 0x6A, 0x16,0x00,0x00,0x00,
            's','e','t','j',
            0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
            0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00
        };
        memcpy(buf + n, setj, sizeof(setj));
        n += sizeof(setj);
    }

    // 12. seta: ESC 0x61 paramLen 7BE 0000 "seta" 7 zero bytes (best-effort len)
    {
        static const unsigned char seta[] = {
            0x1B, 0x61, 0x07,0x00,0x00,0x00,
            's','e','t','a',
            0x00,0x00,0x00,0x00,0x00,0x00,0x00
        };
        memcpy(buf + n, seta, sizeof(seta));
        n += sizeof(seta);
    }

    // 13. setc: ESC 0x63 paramLen 8BE 0000 "setc" copies=1 (confirmed)
    {
        static const unsigned char setc[] = {
            0x1B, 0x63, 0x08,0x00,0x00,0x00,
            's','e','t','c',
            0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00
        };
        memcpy(buf + n, setc, sizeof(setc));
        n += sizeof(setc);
    }

    // 14. Page-level: ESC/P-R2 page start (mono path, confirmed strings)
    // ESC 0;0.48mu  ESC 0;150;150drE  ESC 0mmE  ESC 160isE  ESC 7iaF
    // ESC 5ipP  ESC 2328ibI  ESC 0poE  ESC "SET" 0x01  ESC 14ps  ESC 1cm
    // ESC 0alfP
    {
        static const unsigned char pagecmds[] =
            "\x1b" "0;0.48mu"
            "\x1b" "0;150;150drE"
            "\x1b" "0mmE"
            "\x1b" "160isE"
            "\x1b" "7iaF"
            "\x1b" "5ipP"
            "\x1b" "2328ibI"
            "\x1b" "0poE"
            "\x1b" "SET" "\x01"
            "\x1b" "14ps"
            "\x1b" "1cm"
            "\x1b" "0alfP";
        memcpy(buf + n, pagecmds, sizeof(pagecmds) - 1); // -1 for NUL
        n += sizeof(pagecmds) - 1;
    }

    // 15. One black raster line via ESC d (raster data command)
    {
        // 362 bytes of 0xFF = 2896 black pixels at 360 dpi (~20cm line)
        buf[n++] = 0x1B; buf[n++] = 'd';
        // paramLen 4 big-endian: 362 = 0x016A
        buf[n++] = 0x01; buf[n++] = 0x6A;
        // payload: 362 bytes of 0xFF
        memset(buf + n, 0xFF, 362);
        n += 362;
    }

    // 16. Page end: FF (confirmed - pageStartPage_M emits 0x0c)
    buf[n++] = 0x0C;

    // 17. Job end (confirmed from SendEndJob)
    {
        static const unsigned char endj[] = {
            0x1B,0x6A,0x00,0x00,0x00,'e','n','d','j',          // ESC j endj
            0x1B,0x70,0x01,0x00,0x00,'e','n','d','p',          // ESC p endp
            0x1B,0x40,                                          // ESC @
            0x1B,0x50,0x04,0x00,0x00,'J','S',                   // ESC P JS
            0x1B,0x50,0x02,0x00,0x00,                           // ESC P
            0x40,                                               // @
            0x1B,0x50,0x00,0x00,0x00,'s','t','t','p'            // ESC P sttp
        };
        memcpy(buf + n, endj, sizeof(endj));
        n += sizeof(endj);
    }

    return n;
}

// ---------- CLI ----------

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "--list") == 0) {
        printer_t p;
        if (printer_open(&p) == 0) {
            printf("printer present\n");
            printer_close(&p);
        }
        return 0;
    }

    if (argc > 2 && strcmp(argv[1], "--send") == 0) {
        FILE *f = fopen(argv[2], "rb");
        if (!f) { perror("fopen"); return 1; }
        if (printer_open(&g_printer) != 0) return 1;
        unsigned char chunk[4096];
        size_t r, total = 0;
        while ((r = fread(chunk, 1, sizeof(chunk), f)) > 0) {
            if (printer_write(&g_printer, chunk, r) != 0) {
                fclose(f);
                printer_close(&g_printer);
                return 1;
            }
            total += r;
        }
        fclose(f);
        printf("sent %zu bytes from %s\n", total, argv[2]);
        printer_close(&g_printer);
        return 0;
    }

    if (printer_open(&g_printer) != 0)
        return 1;

    // Read pending status from bulk IN first.
    unsigned char status[64];
    int got = 0;
    libusb_bulk_transfer(g_printer.handle, g_printer.endpoint_in, status,
                         sizeof(status), &got, 200);
    if (got > 0) {
        printf("status: %d bytes:", got);
        for (int i = 0; i < got; i++)
            printf(" %02X", status[i]);
        printf("\n");
    }

    unsigned char buf[4096];
    size_t n = build_job(buf);
    printf("job size: %zu bytes\n", n);

    // Send in 64-byte chunks with 50ms delays - Epson printers NAK a
    // large single transfer but accept the same data in small chunks.
    size_t off = 0;
    while (off < n) {
        size_t chunk = n - off;
        if (chunk > 64) chunk = 64;
        if (printer_write(&g_printer, buf + off, chunk) != 0) {
            printer_close(&g_printer);
            return 1;
        }
        off += chunk;
        struct timespec ts = { 0, 50000000 }; // 50 ms
        nanosleep(&ts, NULL);
    }
    printf("sent %zu bytes to printer\n", n);

    printer_close(&g_printer);
    return 0;
}
