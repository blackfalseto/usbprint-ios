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

// ---------- ESC/P-R command builders ----------

void escpr_init(unsigned char *buf, size_t *n)
{
    // ESC @ = initialize printer
    buf[(*n)++] = 0x1B; buf[(*n)++] = '@';
}

// Set page length in dots (for L3210 at 360 dpi: 1 page ~ 360*11.7 dots tall)
void escpr_page_length(unsigned char *buf, size_t *n, uint16_t dots)
{
    // ESC ( C  4  0  pL pH  -> set page length in dots
    buf[(*n)++] = 0x1B; buf[(*n)++] = '('; buf[(*n)++] = 'C';
    buf[(*n)++] = 4; buf[(*n)++] = 0;
    buf[(*n)++] = dots & 0xFF;
    buf[(*n)++] = (dots >> 8) & 0xFF;
    buf[(*n)++] = 0; buf[(*n)++] = 0;
}

// Set raster graphics: 1-bit monochrome, one band of `height` rows.
// width_bytes = number of bytes per row (1 byte = 8 pixels).
// data is the raw bitmap, height * width_bytes bytes.
// Reference: ESC/P-R Reference Manual, "GS v 0" command.
void escpr_raster_band(unsigned char *buf, size_t *n,
                       uint16_t width_bytes, uint16_t height,
                       const unsigned char *data)
{
    // GS v 0 m xL xH yL yH then data
    buf[(*n)++] = 0x1D; buf[(*n)++] = 'v'; buf[(*n)++] = '0';
    buf[(*n)++] = 0; // m = 0 normal (1 byte per pixel horizontal packing)
    buf[(*n)++] = width_bytes & 0xFF;
    buf[(*n)++] = (width_bytes >> 8) & 0xFF;
    buf[(*n)++] = height & 0xFF;
    buf[(*n)++] = (height >> 8) & 0xFF;
    memcpy(buf + *n, data, (size_t)width_bytes * height);
    *n += (size_t)width_bytes * height;
}

void escpr_form_feed(unsigned char *buf, size_t *n)
{
    buf[(*n)++] = 0x0C; // FF = print and eject page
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
    unsigned char buf[4096];
    size_t n = 0;

    if (minimal) {
        // Minimal test: just ESC @ + form feed. If the printer reacts
        // (paper advances / head moves), transport is fine and the
        // problem is in our raster command framing.
        escpr_init(buf, &n);
        escpr_form_feed(buf, &n);
    } else {
        // ESC @
        escpr_init(buf, &n);

        // ESC ( R 8 0 0 0 0 1 0 R   - select ESC/P-R protocol
        buf[n++] = 0x1B; buf[n++] = '('; buf[n++] = 'R';
        buf[n++] = 8; buf[n++] = 0;
        buf[n++] = 0; buf[n++] = 0; buf[n++] = 0; buf[n++] = 1;
        buf[n++] = 0; buf[n++] = 0; buf[n++] = 0x52;

        // ESC ( U 5 0 90 0 1 - unit = 360 dpi
        buf[n++] = 0x1B; buf[n++] = '('; buf[n++] = 'U';
        buf[n++] = 5; buf[n++] = 0;
        buf[n++] = 0x90; buf[n++] = 0; buf[n++] = 0; buf[n++] = 1;
        buf[n++] = 0;

        // Raster: 8 bytes wide, 8 rows tall, "T" shape
        escpr_raster_band(buf, &n, 8, 8, test_page_data);

        // FF
        escpr_form_feed(buf, &n);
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
