// usbprint core - ESC/P-R2 printer engine for Epson L3210
// V3: replays the EXACT byte stream captured from the official Epson
// Windows driver printing to an L3210 (tools/reference_job.bin).
// This guarantees byte-for-byte compatibility with what the printer accepts.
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

// From the Windows capture: job goes to interrupt OUT endpoint 0x04,
// status polling uses ESC ! (0x1B 0x21) on endpoint 0x02, status read
// from 0x81. Our device has different endpoints though - we keep the
// libusb-discovered ones but try interrupt first, then bulk.

typedef struct {
    libusb_context *ctx;
    libusb_device_handle *handle;
    unsigned char endpoint_out;   // interrupt or bulk OUT
    unsigned char endpoint_in;
    int interface;
    int out_is_interrupt;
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

    struct libusb_config_descriptor *cfg;
    libusb_get_active_config_descriptor(found, &cfg);
    const struct libusb_interface *iface = &cfg->interface[0];
    for (int a = 0; a < iface->num_altsetting; a++) {
        const struct libusb_interface_descriptor *d = &iface->altsetting[a];
        for (int e = 0; e < d->bNumEndpoints; e++) {
            const struct libusb_endpoint_descriptor *ep = &d->endpoint[e];
            int type = ep->bmAttributes & 3;
            if (ep->bEndpointAddress & 0x80) {
                if (type == LIBUSB_TRANSFER_TYPE_BULK ||
                    type == LIBUSB_TRANSFER_TYPE_INTERRUPT)
                    printer->endpoint_in = ep->bEndpointAddress;
            } else {
                // Prefer interrupt OUT (that's what the Windows driver uses);
                // fall back to bulk OUT.
                if (type == LIBUSB_TRANSFER_TYPE_INTERRUPT) {
                    printer->endpoint_out = ep->bEndpointAddress;
                    printer->out_is_interrupt = 1;
                } else if (type == LIBUSB_TRANSFER_TYPE_BULK &&
                           printer->endpoint_out == 0) {
                    printer->endpoint_out = ep->bEndpointAddress;
                }
            }
        }
    }
    libusb_free_config_descriptor(cfg);
    libusb_free_device_list(list, 1);

    printf("endpoints: out=0x%02x (%s) in=0x%02x\n",
           printer->endpoint_out,
           printer->out_is_interrupt ? "interrupt" : "bulk",
           printer->endpoint_in);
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
        int type = p->out_is_interrupt
                       ? LIBUSB_TRANSFER_TYPE_INTERRUPT
                       : LIBUSB_TRANSFER_TYPE_BULK;
        (void)type;
        int r = libusb_interrupt_transfer(p->handle, p->endpoint_out,
                                          (unsigned char *)data, (int)len,
                                          &transferred, 8000);
        if (r != 0) {
            // Retry as bulk in case the endpoint type is misdetected.
            r = libusb_bulk_transfer(p->handle, p->endpoint_out,
                                     (unsigned char *)data, (int)len,
                                     &transferred, 8000);
            if (r != 0) {
                fprintf(stderr, "write failed (int+bulk): %s\n",
                        libusb_error_name(r));
                return -1;
            }
        }
        data += transferred;
        len -= (size_t)transferred;
    }
    return 0;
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

    const char *job_path = "../../tools/reference_job.bin";
    if (argc > 1)
        job_path = argv[1];

    FILE *f = fopen(job_path, "rb");
    if (!f) { perror(job_path); return 1; }

    if (printer_open(&g_printer) != 0) { fclose(f); return 1; }

    // Read IEEE 1284 Device ID (what the Windows driver and NokoPrint do
    // first). bmRequestType=0xA1, bRequest=0x00 (GET_DEVICEID), wIndex =
    // (interface << 8) | altsetting. Response: 2-byte BE length + ID string.
    {
        unsigned char devid[512];
        int rc = libusb_control_transfer(g_printer.handle,
                                         0xA1, 0x00, 0, 0,
                                         devid, sizeof(devid), 2000);
        if (rc > 2) {
            int len = (devid[0] << 8) | devid[1];
            if (len > rc - 2) len = rc - 2;
            printf("device id (%d bytes): %.*s\n", len, len, (char *)devid + 2);
        } else {
            printf("GET_DEVICEID failed: %d\n", rc);
        }
    }

    // Handshake: poll status with ESC ! until the printer responds with
    // its ready status (02 02 01 00 in the Windows capture). This is what
    // the driver does before sending any job data.
    printf("handshake: polling status...\n");
    int ready = 0;
    for (int i = 0; i < 20 && !ready; i++) {
        unsigned char esc_bang[2] = { 0x1B, 0x21 };
        int sent = 0;
        libusb_bulk_transfer(g_printer.handle, g_printer.endpoint_out,
                             esc_bang, 2, &sent, 2000);
        unsigned char st[16];
        int got = 0;
        libusb_bulk_transfer(g_printer.handle, g_printer.endpoint_in, st,
                             sizeof(st), &got, 1000);
        if (got >= 4 && st[0] == 0x02) {
            printf("printer ready after %d polls: %02X %02X %02X %02X\n",
                   i + 1, st[0], st[1], st[2], st[3]);
            ready = 1;
        } else if (got > 0) {
            printf("poll %d: %d bytes:", i + 1, got);
            for (int j = 0; j < got; j++)
                printf(" %02X", st[j]);
            printf("\n");
        }
        struct timespec ts = { 0, 200000000 }; // 200 ms
        nanosleep(&ts, NULL);
    }
    if (!ready)
        printf("warning: printer never signaled ready, trying anyway\n");

    // Send the job in 4KB chunks with generous delays, reading status
    // from the IN endpoint between chunks to keep the printer's flow
    // control happy (the Windows driver polls status constantly).
    unsigned char *chunk = malloc(4096);
    size_t r, total = 0;
    while ((r = fread(chunk, 1, 4096, f)) > 0) {
        if (printer_write(&g_printer, chunk, r) != 0) {
            fprintf(stderr, "failed at offset %zu\n", total);
            free(chunk);
            fclose(f);
            printer_close(&g_printer);
            return 1;
        }
        total += r;
        // Read status (non-blocking-ish, 50ms timeout) - the Windows
        // driver does ESC ! status polls between data chunks.
        unsigned char st[16];
        int got = 0;
        libusb_bulk_transfer(g_printer.handle, g_printer.endpoint_in, st,
                             sizeof(st), &got, 50);
        struct timespec ts = { 0, 100000000 }; // 100 ms
        nanosleep(&ts, NULL);
        if (total % 65536 == 0)
            printf("  %zu / 443262\n", total);
    }
    free(chunk);
    fclose(f);
    printf("sent %zu bytes from %s\n", total, job_path);

    printer_close(&g_printer);
    return 0;
}
