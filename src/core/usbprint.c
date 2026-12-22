// usbprint core - ESC/P-R printer engine
// Portable C, compiles on macOS / Linux / iOS (jailbroken, rootless via roothide/Dopamine).
//
// Build:
//   make            -> usbprint CLI
//
// On iOS with roothide, link statically against libusb (one line):
//   cc -O2 -Wall -Wextra -std=c11 -I/usr/include/libusb-1.0 -o usbprint usbprint.c /usr/lib/libusb-1.0.a -framework IOKit -framework CoreFoundation -framework Security -lobjc
//   ldid -S../../tools/entitlements.plist ./usbprint

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include <libusb-1.0/libusb.h>

// Epson vendor ID and known product IDs for L-series ink tank printers.
#define EPSON_VID 0x04B8
#define L3210_PID 0x1188 // confirmed on real Epson L3210 (iPhone, roothide)

#define USB_CLASS_PRINTER 7

typedef struct {
    libusb_context *ctx;          // must outlive handle
    libusb_device_handle *handle;
    unsigned char endpoint_out;
    unsigned char endpoint_in;
    int interface;
} printer_t;

// ---------- device discovery ----------

// Find the first USB device that is class 7 (printer) or matches the
// Epson vendor ID. Fills *printer on success, returns 0. Returns -1 on error.
int printer_open(printer_t *printer)
{
    memset(printer, 0, sizeof(*printer));
    printer->interface = -1;

    if (libusb_init(&printer->ctx) < 0) {
        fprintf(stderr, "libusb_init failed\n");
        return -1;
    }

    ssize_t count = 0;
    libusb_device **list = NULL;
    count = libusb_get_device_list(printer->ctx, &list);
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

        if (desc.bDeviceClass == USB_CLASS_PRINTER ||
            desc.idVendor == EPSON_VID) {
            found = list[i];
            break;
        }
    }

    if (!found) {
        fprintf(stderr, "no USB printer found (looked for class 7 / Epson 0x04B8)\n");
        libusb_free_device_list(list, 1);
        libusb_exit(printer->ctx);
        return -1;
    }

    struct libusb_device_descriptor desc;
    libusb_get_device_descriptor(found, &desc);
    printf("found printer: VID=%04x PID=%04x\n", desc.idVendor, desc.idProduct);

    if (libusb_open(found, &printer->handle) != 0) {
        fprintf(stderr, "libusb_open failed (on iOS this is usually an entitlements problem)\n");
        libusb_free_device_list(list, 1);
        libusb_exit(printer->ctx);
        return -1;
    }

    // Detach any kernel driver (Linux dev boxes have usblp; iOS has none).
    libusb_kernel_driver_active(printer->handle, 0);
    if (libusb_claim_interface(printer->handle, 0) != 0) {
        fprintf(stderr, "claim_interface 0 failed\n");
        libusb_close(printer->handle);
        libusb_free_device_list(list, 1);
        libusb_exit(printer->ctx);
        return -1;
    }
    printer->interface = 0;

    // List available alt-settings of interface 0 for diagnostics.
    // (cfg/iface declared below with the endpoint walk)
    // Printer class-specific request GET_PORT_STATUS (bRequest=0x01).
    // Returns 1 byte: bit5=paper empty, bit3=select, bit0=not error.
    unsigned char port_status = 0;
    int rc = libusb_control_transfer(printer->handle,
                                     0xA1,        // class IN interface
                                     0x01,        // GET_PORT_STATUS
                                     0, 0,
                                     &port_status, 1, 2000);
    if (rc == 1)
        printf("port status: 0x%02X (paper_empty=%d selected=%d error=%d)\n",
               port_status,
               (port_status >> 5) & 1,
               (port_status >> 3) & 1,
               !(port_status & 1));
    else
        printf("GET_PORT_STATUS failed: %d\n", rc);

    // Walk endpoints of interface 0: bulk OUT = writing, bulk IN = status.
    struct libusb_config_descriptor *cfg;
    libusb_get_active_config_descriptor(found, &cfg);
    const struct libusb_interface *iface = &cfg->interface[0];
    printf("interface 0 altsettings: %d\n", iface->num_altsetting);
    for (int a = 0; a < iface->num_altsetting; a++) {
        const struct libusb_interface_descriptor *d = &iface->altsetting[a];
        printf("  alt %d: class=%d subclass=%d proto=%d endpoints=%d\n",
               a, d->bInterfaceClass, d->bInterfaceSubClass,
               d->bInterfaceProtocol, d->bNumEndpoints);
    }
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

    printf("endpoints: out=0x%02x in=0x%02x\n", printer->endpoint_out, printer->endpoint_in);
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

// Write raw bytes to the printer's bulk OUT endpoint. Blocks until sent.
int printer_write(printer_t *p, const unsigned char *data, size_t len)
{
    int transferred = 0;
    while (len > 0) {
        int r = libusb_bulk_transfer(p->handle, p->endpoint_out,
                                     (unsigned char *)data, (int)len,
                                     &transferred, 5000);
        if (r != 0) {
            fprintf(stderr, "bulk_transfer failed: %s\n", libusb_error_name(r));
            return -1;
        }
        data += transferred;
        len -= (size_t)transferred;
    }
    return 0;
}

// ---------- ESC/P-R (real) command builders ----------

// Epson ESC/P-R uses a "remote mode" command system with named commands.
// Class command framing: ESC <char> <paramLen:4 LE> <name:4> <params>
// Remote command framing: <name:2> <paramLen:4 LE> <params>

// Append 4-byte little-endian value.
static void put32le(unsigned char *buf, size_t *n, uint32_t v)
{
    buf[(*n)++] = v & 0xFF;
    buf[(*n)++] = (v >> 8) & 0xFF;
    buf[(*n)++] = (v >> 16) & 0xFF;
    buf[(*n)++] = (v >> 24) & 0xFF;
}

// ESC @ - initialize printer (kept from classic ESC/P-R, valid in ESC/P-R too)
static void escpr_init(unsigned char *buf, size_t *n)
{
    buf[(*n)++] = 0x1B; buf[(*n)++] = '@';
}

// EJL exit packet - Epson-specific, must be sent at job start.
static void escpr_ejl_exit(unsigned char *buf, size_t *n)
{
    static const unsigned char ejl[] = {
        0x00, 0x00, 0x00,
        0x1B, 0x01,
        '@', 'E', 'J', 'L', ' ', '1', '2', '8', '4', '.', '4', 0x0A,
        '@', 'E', 'J', 'L', ' ', ' ', ' ', ' ', ' ', 0x0A
    };
    memcpy(buf + *n, ejl, sizeof(ejl));
    *n += sizeof(ejl);
}

// ESC ( R "REMOTE1" - enter remote config mode.
static void escpr_remote_enter(unsigned char *buf, size_t *n)
{
    buf[(*n)++] = 0x1B; buf[(*n)++] = '('; buf[(*n)++] = 'R';
    put32le(buf, n, 8); // paramLen = 8
    memcpy(buf + *n, "REMOTE1", 7);
    *n += 7;
}

// ESC ( R "ESCPR" - select ESC/P-R raster mode.
static void escpr_select_escpr(unsigned char *buf, size_t *n)
{
    buf[(*n)++] = 0x1B; buf[(*n)++] = '('; buf[(*n)++] = 'R';
    put32le(buf, n, 6); // paramLen = 6
    memcpy(buf + *n, "ESCPR", 5);
    *n += 5;
}

// Exit remote mode.
static void escpr_remote_exit(unsigned char *buf, size_t *n)
{
    buf[(*n)++] = 0x1B; buf[(*n)++] = 0x00; buf[(*n)++] = 0x00; buf[(*n)++] = 0x00;
}

// Remote JS - job start.
static void escpr_remote_js(unsigned char *buf, size_t *n)
{
    memcpy(buf + *n, "JS", 2); *n += 2;
    put32le(buf, n, 4);
    buf[(*n)++] = 0; buf[(*n)++] = 0; buf[(*n)++] = 0; buf[(*n)++] = 0;
}

// Remote JH - job header (client tag).
static void escpr_remote_jh(unsigned char *buf, size_t *n)
{
    memcpy(buf + *n, "JH", 2); *n += 2;
    put32le(buf, n, 14); // paramLen = 14
    buf[(*n)++] = 0; buf[(*n)++] = 0; buf[(*n)++] = 0; buf[(*n)++] = 0;
    memcpy(buf + *n, "ESCPRlib", 8);
    *n += 8;
}

// Remote PP - paper source (auto).
static void escpr_remote_pp(unsigned char *buf, size_t *n)
{
    memcpy(buf + *n, "PP", 2); *n += 2;
    put32le(buf, n, 3);
    buf[(*n)++] = 0x01; buf[(*n)++] = 0xFF;
}

// ESC d "dsnd" - send one raster line (RGB, 3 bytes per pixel).
// x_off, y_off in dots. data_size = number of RGB bytes (pixels*3).
static void escpr_dsnd(unsigned char *buf, size_t *n,
                       uint16_t x_off, uint16_t y_off,
                       const unsigned char *rgb, uint16_t data_size)
{
    buf[(*n)++] = 0x1B; buf[(*n)++] = 'd';
    put32le(buf, n, 4 + 4 + 4 + (uint32_t)data_size); // paramLen
    memcpy(buf + *n, "dsnd", 4); *n += 4;
    buf[(*n)++] = (x_off >> 8) & 0xFF; buf[(*n)++] = x_off & 0xFF; // BE
    buf[(*n)++] = (y_off >> 8) & 0xFF; buf[(*n)++] = y_off & 0xFF; // BE
    buf[(*n)++] = 0x00; // compression: none
    buf[(*n)++] = (data_size >> 8) & 0xFF; buf[(*n)++] = data_size & 0xFF; // BE
    memcpy(buf + *n, rgb, data_size);
    *n += data_size;
}

// ESC p "sttp" - start page.
static void escpr_sttp(unsigned char *buf, size_t *n)
{
    buf[(*n)++] = 0x1B; buf[(*n)++] = 'p';
    put32le(buf, n, 4);
    memcpy(buf + *n, "sttp", 4); *n += 4;
}

// ESC p "endp" - end page.
static void escpr_endp(unsigned char *buf, size_t *n)
{
    buf[(*n)++] = 0x1B; buf[(*n)++] = 'p';
    put32le(buf, n, 5);
    memcpy(buf + *n, "endp", 4); *n += 4;
    buf[(*n)++] = 0x00;
}

// ESC j "endj" - end job.
static void escpr_endj(unsigned char *buf, size_t *n)
{
    buf[(*n)++] = 0x1B; buf[(*n)++] = 'j';
    put32le(buf, n, 4);
    memcpy(buf + *n, "endj", 4); *n += 4;
}

// ---------- diagnostics ----------

static void list_all_usb_devices(void)
{
    libusb_context *ctx = NULL;
    if (libusb_init(&ctx) < 0) {
        fprintf(stderr, "libusb_init failed\n");
        return;
    }
    libusb_device **list = NULL;
    ssize_t count = libusb_get_device_list(ctx, &list);
    printf("USB devices visible to libusb: %zd\n", count);
    for (ssize_t i = 0; i < count; i++) {
        struct libusb_device_descriptor desc;
        if (libusb_get_device_descriptor(list[i], &desc) == 0) {
            printf("  [%zd] VID=%04x PID=%04x class=%02x\n",
                   i, desc.idVendor, desc.idProduct, desc.bDeviceClass);
        }
    }
    if (list) libusb_free_device_list(list, 1);
    libusb_exit(ctx);
}

// ---------- CLI ----------

static const unsigned char test_page_data[] = {
    // 8x8 "T" shape, one band, as a demo of raster output
    0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x18, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x18, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x18, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x18, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x18, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x18, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x18, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

int main(int argc, char **argv)
{
    printer_t printer;

    if (argc > 1 && strcmp(argv[1], "--list") == 0) {
        list_all_usb_devices();
        if (printer_open(&printer) == 0) {
            printf("printer present\n");
            printer_close(&printer);
        }
        return 0;
    }

    int minimal = (argc > 1 && strcmp(argv[1], "--min") == 0);

    if (printer_open(&printer) != 0)
        return 1;

    // Read pending status from bulk IN first (clears any stale NAK state).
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

    // Proper ESC/P-R job:
    // 1. ESC @ - initialize
    // 2. ESC ( R - select protocol (ESC/P-R)
    // 3. ESC ( U - set unit (360 dpi)
    // 4. GS ( L / GS ( V - page setup
    // 5. GS v 0 - raster data
    // 6. FF - print and eject
    unsigned char buf[8192];
    size_t n = 0;

    if (minimal) {
        // Minimal test: EJL + ESC @ + start/end page (no raster).
        escpr_ejl_exit(buf, &n);
        escpr_init(buf, &n);
        escpr_sttp(buf, &n);
        escpr_endp(buf, &n);
        escpr_endj(buf, &n);
    } else {
        // Full ESC/P-R job:
        escpr_ejl_exit(buf, &n);      // EJL exit packet
        escpr_init(buf, &n);          // ESC @
        escpr_remote_enter(buf, &n);  // ESC ( R "REMOTE1"
        escpr_remote_js(buf, &n);     // JS job start
        escpr_remote_jh(buf, &n);     // JH client tag
        escpr_remote_pp(buf, &n);     // PP paper source auto
        escpr_remote_exit(buf, &n);   // exit remote mode
        escpr_select_escpr(buf, &n);  // ESC ( R "ESCPR"
        escpr_sttp(buf, &n);          // start page

        // One raster line: 8 pixels of black (RGB 000000 x8 = 24 bytes).
        // This is a single black line 8 pixels wide.
        unsigned char rgb_line[24];
        memset(rgb_line, 0, sizeof(rgb_line));
        escpr_dsnd(buf, &n, 0, 0, rgb_line, sizeof(rgb_line));

        escpr_endp(buf, &n);          // end page
        escpr_endj(buf, &n);          // end job
    }

    if (printer_write(&printer, buf, n) != 0) {
        // Retry once with longer timeout - printer may just be busy.
        fprintf(stderr, "first write timed out, retrying with 15s timeout...\n");
        int transferred = 0;
        int r = libusb_bulk_transfer(printer.handle, printer.endpoint_out,
                                     buf, (int)n, &transferred, 15000);
        if (r != 0) {
            fprintf(stderr, "retry failed: %s\n", libusb_error_name(r));
            printer_close(&printer);
            return 1;
        }
        printf("retry sent %d bytes\n", transferred);
    }
    printf("sent %zu bytes to printer\n", n);

    printer_close(&printer);
    return 0;
}
