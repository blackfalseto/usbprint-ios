# Core engine build - portable (macOS / Linux / iOS via roothide/Dopamine)
#
# The engine links against Epson's official libescpr2 (vendored in
# ../escpr2/) for correct ESC/P-R2 byte generation, plus libusb for USB.

CC ?= clang
CFLAGS ?= -O2 -Wall -Wextra -std=gnu11

# Epson escpr2 library (ARM64 static, vendored)
ESCPR2_DIR := ../escpr2/escprlib
ESCPR2_INC := -I$(ESCPR2_DIR)/include
ESCPR2_LIB := $(ESCPR2_DIR)/lib/libescpr2_aarch64.a

UNAME := $(shell uname)
ifeq ($(UNAME),Darwin)
  # macOS: libusb via Homebrew (dev only; escpr2 lib is ARM64 iOS-compatible)
  LIBUSB_CFLAGS := $(shell pkg-config --cflags libusb-1.0 2>/dev/null || echo -I/opt/homebrew/include)
  LIBUSB_LIBS := $(shell pkg-config --libs libusb-1.0 2>/dev/null || echo -L/opt/homebrew/lib -lusb-1.0)
  EXTRA_LIBS :=
else
  # Linux dev box or iOS (roothide/Dopamine rootless)
  ifneq ($(wildcard /var/jb/usr/include/libusb-1.0/libusb.h),)
    # iOS rootless
    LIBUSB_CFLAGS := -I/var/jb/usr/include/libusb-1.0
    LIBUSB_LIBS := /var/jb/usr/lib/libusb-1.0.a
    # iOS needs frameworks for the static lib's IOKit calls
    EXTRA_LIBS := -framework IOKit -framework CoreFoundation -framework Security -lobjc
  else
    LIBUSB_CFLAGS := $(shell pkg-config --cflags libusb-1.0)
    LIBUSB_LIBS := $(shell pkg-config --libs libusb-1.0)
    EXTRA_LIBS :=
  endif
endif

all: usbprint

usbprint: usbprint.c chk_shims.c
	$(CC) $(CFLAGS) $(LIBUSB_CFLAGS) $(ESCPR2_INC) -o $@ \
		usbprint.c chk_shims.c $(ESCPR2_LIB) $(LIBUSB_LIBS) $(EXTRA_LIBS)

# iOS static-link variant (matches what the docs say)
# Note: -framework only works with clang targeting Apple; on a Linux dev
# box use `make` instead. On the iPhone use clang from Procursus.
ios:
	@echo "Use the manual cc command from docs/build-ios.md on the iPhone"

clean:
	rm -f usbprint

.PHONY: all ios clean
