# Core engine build - portable (macOS / Linux / iOS via Dopamine rootless)

CC ?= clang
CFLAGS ?= -O2 -Wall -Wextra -std=c11

# Dopamine (rootless iOS) puts libusb under /var/jb
# Detect and set include/lib paths accordingly.
UNAME := $(shell uname)
ifeq ($(UNAME),Darwin)
  # macOS: libusb via Homebrew
  LIBUSB_CFLAGS := $(shell pkg-config --cflags libusb-1.0 2>/dev/null || echo -I/opt/homebrew/include)
  LIBUSB_LIBS := $(shell pkg-config --libs libusb-1.0 2>/dev/null || echo -L/opt/homebrew/lib -lusb-1.0)
else ifeq ($(UNAME),Linux)
  # Linux dev box or iOS (Dopamine)
  ifneq ($(wildcard /var/jb/usr/include/libusb-1.0/libusb.h),)
    # iOS rootless (Dopamine)
    LIBUSB_CFLAGS := -I/var/jb/usr/include/libusb-1.0
    LIBUSB_LIBS := -L/var/jb/usr/lib -lusb-1.0
    TARGET := ios
  else
    LIBUSB_CFLAGS := $(shell pkg-config --cflags libusb-1.0)
    LIBUSB_LIBS := $(shell pkg-config --libs libusb-1.0)
  endif
endif

all: usbprint

usbprint: usbprint.c
	$(CC) $(CFLAGS) $(LIBUSB_CFLAGS) -o $@ $< $(LIBUSB_LIBS)

ios: usbprint.c
	# Cross-compile for iOS (arm64) - needs iOS SDK, see docs/build-ios.md
	@echo "See docs/build-ios.md for iOS cross-compilation"

clean:
	rm -f usbprint

.PHONY: all ios clean
