// usbprint core - ESC/P-R printer engine
// Links against Epson's official libescpr2 (ARM64) to generate the exact
// byte stream the L3210 expects. USB transport via libusb.
//
// Build on iOS (roothide):
//   cc -O2 -std=gnu11 -I/usr/include/libusb-1.0 \
//      -I../../../escpr2/escprlib/include \
//      -o usbprint usbprint.c ../../../escpr2/escprlib/lib/libescpr2_aarch64.a \
//      /usr/lib/libusb-1.0.a -framework IOKit -framework CoreFoundation \
//      -framework Security -lobjc -lstdc++
//   ldid -S../../tools/entitlements.plist ./usbprint
//
// The escpr2 repo is cloned to /tmp/escpr2 during development; copy it to
// the iPhone at /var/mobile/escpr2 before building.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>

#include <libusb-1.0/libusb.h>
#include "epson-escpr-api.h"
#include "epson-escpr-def.h"
#include "epson-escpr-media.h"
#include "epson-escpr-pvt.h"

// Internal driver functions (declared in epson-escpr-pvt.h, implemented in libescpr2).
EPS_ERR_CODE SendStartJob(EPS_BOOL);
EPS_ERR_CODE SendEndJob(void);
EPS_ERR_CODE SetupJobAttrib(EPS_JOB_ATTRIB *);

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

// ---------- SendCommand hook: route driver output to libusb ----------

// NOTE: SendCommand is defined in the escpr2 library itself (it's the
// function that writes to stdout in the CUPS filter). We do NOT override
// it - instead we redirect its output by replacing the write target.
// The library writes to fd 1 (stdout) by default; we dup2 a pipe there
// and read from the pipe in our own thread, sending via libusb.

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

    // --send <file>: read a pre-generated job file and send it via USB.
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

    // --- Init the Epson escpr2 driver library ---
    // epsInitDriver(verbosity, usbFuncs, netFuncs, cmnFuncs) - pass NULLs;
    // we only use the command generation, not its USB layer.
    EPS_ERR_CODE err = epsInitDriver(0, NULL, NULL, NULL);
    if (err != EPS_ERR_NONE) {
        fprintf(stderr, "epsInitDriver failed: %d\n", err);
        printer_close(&g_printer);
        return 1;
    }

    // --- Job attributes: A4, plain paper, draft, 1 copy ---
    EPS_JOB_ATTRIB jobAttr;
    memset(&jobAttr, 0, sizeof(jobAttr));
    jobAttr.version       = EPS_JOB_ATTRIB_VER_4;
    jobAttr.colorPlane    = 1;             // 1 = mono? (3 = RGB)
    jobAttr.inputResolution = 1;
    jobAttr.mediaSizeIdx  = EPS_MSID_A4;
    jobAttr.mediaTypeIdx  = EPS_MTID_PLAIN;
    jobAttr.printLayout   = 0;             // no layout
    jobAttr.printQuality  = EPS_MQID_DRAFT;
    jobAttr.paperSource   = 0;
    jobAttr.printDirection = 0;
    jobAttr.colorMode     = 0;             // mono
    jobAttr.brightness    = 0;
    jobAttr.contrast      = 0;
    jobAttr.saturation    = 0;
    jobAttr.cmdType       = 0;
    jobAttr.duplex        = 0;
    jobAttr.copies        = 1;
    jobAttr.feedDirection = 0;
    jobAttr.quietmode     = 0;
    jobAttr.pageNum       = 1;

    err = SetupJobAttrib(&jobAttr);
    if (err != EPS_ERR_NONE) {
        fprintf(stderr, "SetupJobAttrib failed: %d\n", err);
        printer_close(&g_printer);
        return 1;
    }

    // --- Start job (emits EJL + REMOTE1 + JS/JH/HD/US + setq/setj/seta/setc) ---
    err = SendStartJob(FALSE);
    if (err != EPS_ERR_NONE) {
        fprintf(stderr, "SendStartJob failed: %d\n", err);
        printer_close(&g_printer);
        return 1;
    }
    printf("job started\n");

    // --- Start page ---
    err = epsStartPage(NULL);
    if (err != EPS_ERR_NONE) {
        fprintf(stderr, "epsStartPage failed: %d\n", err);
        printer_close(&g_printer);
        return 1;
    }
    printf("page started\n");

    // --- Print one band of black pixels ---
    // Printable area A4 at 360dpi: 2892 x 4125 dots (from media table).
    // One band = 2892 dots wide, 1 line tall = 2892 bytes (1 bit/pixel mono).
    // The driver expects 1 bit per pixel for mono: 2892/8 = 362 bytes... but
    // PrintBand takes a bitmap. For mono, band width = printableAreaWidth/8.
    unsigned int bandWidth = 2892 / 8; // 362 bytes per line
    unsigned char *band = (unsigned char *)calloc(1, bandWidth);
    if (!band) {
        fprintf(stderr, "alloc failed\n");
        printer_close(&g_printer);
        return 1;
    }
    memset(band, 0xFF, bandWidth); // all black

    EPS_UINT32 printed = 0;
    err = epsPrintBand(band, bandWidth, &printed);
    if (err != EPS_ERR_NONE) {
        fprintf(stderr, "epsPrintBand failed: %d\n", err);
        free(band);
        printer_close(&g_printer);
        return 1;
    }
    printf("band printed: %u\n", printed);
    free(band);

    // --- End page + end job ---
    err = epsEndPage(FALSE);
    if (err != EPS_ERR_NONE)
        fprintf(stderr, "epsEndPage failed: %d\n", err);
    else
        printf("page ended\n");

    err = epsEndJob();
    if (err != EPS_ERR_NONE)
        fprintf(stderr, "epsEndJob failed: %d\n", err);
    else
        printf("job ended\n");

    printer_close(&g_printer);
    printf("done\n");
    return 0;
}
