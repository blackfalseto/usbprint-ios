// usbprint core - ESC/P-R printer engine (real Epson ESC/P-R2 framing)
// Extracted from Epson's official epson-inkjet-printer-escpr2 driver
// (disassembly of escprlib static libs - see docs/escpr.md).
//
// Build on iOS (roothide) - static link:
//   cc -O2 -Wall -Wextra -std=c11 -I/usr/include/libusb-1.0 -o usbprint usbprint.c /usr/lib/libusb-1.0.a -framework IOKit -framework CoreFoundation -framework Security -lobjc
//   ldid -S../../tools/entitlements.plist ./usbprint

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <libusb-1.0/libusb.h>

#define EPSON_VID 0x04B8
#define L3210_PID 0x1188 // confirmed on real Epson L3210 (iPhone, roothide)

#define USB_CLASS_PRINTER 7

typedef struct {
    libusb_context *ctx;
    libusb_device_handle *handle;
    unsigned char endpoint_out;
    unsigned char endpoint_in;
    int interface;
} printer_t;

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
        fprintf(stderr, "libusb_get_device_list failed\n");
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

    // Printer class GET_PORT_STATUS.
    unsigned char port_status = 0;
    int rc = libusb_control_transfer(printer->handle, 0xA1, 0x01, 0, 0,
                                     &port_status, 1, 2000);
    if (rc == 1)
        printf("port status: 0x%02X (paper_empty=%d selected=%d error=%d)\n",
               port_status, (port_status >> 5) & 1,
               (port_status >> 3) & 1, !(port_status & 1));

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

// ---------- transport ----------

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

// ---------- ESC/P-R2 job sequence (from Epson driver, exact bytes) ----------

static void put32le(unsigned char *buf, size_t *n, uint32_t v)
{
    buf[(*n)++] = v & 0xFF;
    buf[(*n)++] = (v >> 8) & 0xFF;
    buf[(*n)++] = (v >> 16) & 0xFF;
    buf[(*n)++] = (v >> 24) & 0xFF;
}

static void cmd(unsigned char *buf, size_t *n,
                unsigned char cls, uint32_t paramLen,
                const char *name, const unsigned char *params, size_t paramBytes)
{
    buf[(*n)++] = 0x1B; buf[(*n)++] = cls;
    put32le(buf, n, paramLen);
    if (name) { memcpy(buf + *n, name, 4); *n += 4; }
    if (params && paramBytes) { memcpy(buf + *n, params, paramBytes); *n += paramBytes; }
}

// Build the full ESC/P-R2 job for one black line at 360 dpi on A4.
// Total ~230 bytes, derived from SendStartJob / SendEndJob disassembly.
static size_t build_job(unsigned char *buf)
{
    size_t n = 0;

    // --- SendStartJob ---
    // 1. ESC @ + "@EJL 1284.4\n@EJL     \n" (init exit packet, 25 bytes payload)
    static const unsigned char ejl_packet[] = {
        '@','E','J','L',' ','1','2','8','4','.','4',0x0A,
        '@','E','J','L',' ',' ',' ',' ',' ',0x0A
    };
    buf[n++] = 0x1B; buf[n++] = '@';
    memcpy(buf + n, ejl_packet, sizeof(ejl_packet));
    n += sizeof(ejl_packet);

    // 2. bare ESC @
    buf[n++] = 0x1B; buf[n++] = '@';

    // 3. ESC ( R 08 00 00 "REMOTE1" - enter remote mode
    {
        const unsigned char remote1[] = {
            0x1B, 0x28, 0x52, 0x08, 0x00, 0x00,
            'R','E','M','O','T','E','1'
        };
        memcpy(buf + n, remote1, sizeof(remote1));
        n += sizeof(remote1);
    }

    // 4. ESC P 04 00 00 "JS" + 4 bytes (copies=1, colorPlane=0)
    {
        const unsigned char js_params[] = { 0x01, 0x00, 0x00, 0x00 };
        buf[n++] = 0x1B; buf[n++] = 0x50;
        put32le(buf, &n, 0x08);
        memcpy(buf + n, "JS", 2); n += 2;
        memcpy(buf + n, js_params, sizeof(js_params));
        n += sizeof(js_params);
    }

    // 5. ESC P 0e 00 00 "JH" + 12 bytes (paper dims, all zero = default)
    buf[n++] = 0x1B; buf[n++] = 0x50;
    put32le(buf, &n, 0x0E);
    memcpy(buf + n, "JH", 2); n += 2;
    memset(buf + n, 0, 12); n += 12;

    // 6. ESC P 03 00 00 "HD" + 3 bytes (media type=0 plain, quality default)
    buf[n++] = 0x1B; buf[n++] = 0x50;
    put32le(buf, &n, 0x03);
    memcpy(buf + n, "HD", 2); n += 2;
    buf[n++] = 0x00; buf[n++] = 0x00; buf[n++] = 0x00;

    // 7. ESC P 03 00 00 "US" + 3 bytes (paper source auto)
    buf[n++] = 0x1B; buf[n++] = 0x50;
    put32le(buf, &n, 0x03);
    memcpy(buf + n, "US", 2); n += 2;
    buf[n++] = 0x00; buf[n++] = 0x00; buf[n++] = 0x00;

    // 8. ESC q 09 00 00 "setq" + 9 bytes (quality defaults)
    buf[n++] = 0x1B; buf[n++] = 'q';
    put32le(buf, &n, 0x09);
    memcpy(buf + n, "setq", 4); n += 4;
    memset(buf + n, 0, 9); n += 9;

    // 9. ESC j 16 00 00 "setj" + 22 bytes (media size/layout, zero default)
    buf[n++] = 0x1B; buf[n++] = 'j';
    put32le(buf, &n, 0x16);
    memcpy(buf + n, "setj", 4); n += 4;
    memset(buf + n, 0, 22); n += 22;

    // 10. ESC a 04 00 00 "seta" + 7 bytes (attributes)
    buf[n++] = 0x1B; buf[n++] = 'a';
    put32le(buf, &n, 0x04);
    memcpy(buf + n, "seta", 4); n += 4;
    memset(buf + n, 0, 7); n += 7;

    // 11. ESC c 01 00 00 "setc" + 8 bytes (color)
    buf[n++] = 0x1B; buf[n++] = 'c';
    put32le(buf, &n, 0x01);
    memcpy(buf + n, "setc", 4); n += 4;
    memset(buf + n, 0, 8); n += 8;

    // 12. ESC ( R 07 00 00 "ESCPR" - exit remote mode
    {
        const unsigned char escpr[] = {
            0x1B, 0x28, 0x52, 0x07, 0x00, 0x00,
            'E','S','C','P','R'
        };
        memcpy(buf + n, escpr, sizeof(escpr));
        n += sizeof(escpr);
    }

    // --- page data: one black line via ESC d ---
    // ESC d <len:4 LE> <data> - raster line (TIFF-packbits compressed normally,
    // but raw also accepted for short lines).
    {
        // 8 bytes of 0xFF = 64 black pixels at 360 dpi (~5.6mm line)
        const unsigned char line[] = { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF };
        buf[n++] = 0x1B; buf[n++] = 'd';
        put32le(buf, &n, (uint32_t)sizeof(line));
        memcpy(buf + n, line, sizeof(line));
        n += sizeof(line);
    }

    // --- SendEndJob ---
    // ESC j 00 00 00 "endj"
    {
        const unsigned char endj[] = { 0x1B,0x6a,0x00,0x00,0x00,'e','n','d','j' };
        memcpy(buf + n, endj, sizeof(endj));
        n += sizeof(endj);
    }
    // ESC p 01 00 00 "endp"
    {
        const unsigned char endp[] = { 0x1B,0x70,0x01,0x00,0x00,'e','n','d','p' };
        memcpy(buf + n, endp, sizeof(endp));
        n += sizeof(endp);
    }
    // ESC @
    buf[n++] = 0x1B; buf[n++] = '@';
    // ESC P 04 00 00 "JS" (empty payload)
    buf[n++] = 0x1B; buf[n++] = 0x50;
    put32le(buf, &n, 0x04);
    memcpy(buf + n, "JS", 2); n += 2;
    // ESC P 02 00 00
    buf[n++] = 0x1B; buf[n++] = 0x50;
    put32le(buf, &n, 0x02);
    // @
    buf[n++] = '@';
    // ESC P 00 00 00 "sttp"
    buf[n++] = 0x1B; buf[n++] = 0x50;
    put32le(buf, &n, 0x00);
    memcpy(buf + n, "sttp", 4); n += 4;

    return n;
}

// ---------- CLI ----------

int main(int argc, char **argv)
{
    printer_t printer;

    if (argc > 1 && strcmp(argv[1], "--list") == 0) {
        libusb_context *ctx = NULL;
        if (libusb_init(&ctx) == 0) {
            libusb_device **list = NULL;
            ssize_t count = libusb_get_device_list(ctx, &list);
            printf("USB devices visible to libusb: %zd\n", count);
            for (ssize_t i = 0; i < count; i++) {
                struct libusb_device_descriptor desc;
                if (libusb_get_device_descriptor(list[i], &desc) == 0)
                    printf("  [%zd] VID=%04x PID=%04x class=%02x\n",
                           i, desc.idVendor, desc.idProduct, desc.bDeviceClass);
            }
            if (list) libusb_free_device_list(list, 1);
            libusb_exit(ctx);
        }
        return 0;
    }

    if (printer_open(&printer) != 0)
        return 1;

    // Read pending status from bulk IN first.
    unsigned char status[64];
    int got = 0;
    libusb_bulk_transfer(printer.handle, printer.endpoint_in, status,
                         sizeof(status), &got, 200);
    if (got > 0) {
        printf("status: %d bytes:", got);
        for (int i = 0; i < got; i++)
            printf(" %02X", status[i]);
        printf("\n");
    }

    unsigned char buf[2048];
    size_t n = build_job(buf);
    printf("job size: %zu bytes\n", n);

    // Send job in segments with delays - Epson printers process remote-mode
    // commands asynchronously and NAK subsequent data if sent too fast.
    size_t off = 0;
    while (off < n) {
        size_t chunk = n - off;
        if (chunk > 64) chunk = 64;
        if (printer_write(&printer, buf + off, chunk) != 0) {
            printer_close(&printer);
            return 1;
        }
        off += chunk;
        printf("  sent %zu/%zu\n", off, n);
        libusb_handle_events_completed(printer.ctx, NULL);
        struct timespec ts = { 0, 50000000 }; // 50 ms
        nanosleep(&ts, NULL);
    }
    printf("sent %zu bytes to printer\n", n);

    printer_close(&printer);
    return 0;
}
