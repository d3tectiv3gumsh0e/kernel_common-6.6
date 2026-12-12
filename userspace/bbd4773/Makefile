# Userspace BBD daemon for BCM4773 on Exynos5433 Note 4
#
# Self-contained userspace daemon that runs the BCM4773 BBD protocol stack.
# Communicates with the BCM4773 sensor hub over /dev/spidev0.0 using the
# Broadcom BBD framing protocol (escape/SOP/EOP framing with CRC8).
#
# GPIO control lines (MCU_REQ, HOST_REQ, NRESET) are accessed via sysfs
# (no libgpiod dependency).
#
# Decoded accelerometer/gyro/magnetometer packets are injected to Android
# through /dev/uinput as an input device named "bcm4773-accel".
#

CC      ?= aarch64-linux-gnu-gcc
CFLAGS  ?= -O2 -Wall -Wno-unused-function -Wno-unused-variable \
           -Wno-unused-parameter -Wno-format-truncation -std=gnu99
LDLIBS  ?= -lm

all: bbd4773

bbd4773: daemon.c
	$(CC) $(CFLAGS) -o $@ daemon.c $(LDLIBS)

patch: extract_patch.py
	./extract_patch.py -o bbd_patch.bin

clean:
	rm -f bbd4773 bbd_patch.bin
