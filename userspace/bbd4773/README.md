# bbd4773 — userspace BCM4773 sensor hub daemon

Runs Broadcom's BBD protocol stack in userspace, talking to the BCM4773
sensor hub over `/dev/spidev0.0` with three libgpiod control lines.
Decoded accel/gyro/mag packets are injected into Android through `/dev/uinput`.

## Build

The daemon reuses Broadcom's transport-layer code from the 3.10 kernel
source virtually verbatim. Kernel-only headers are replaced by the shims
in `shim/`. Point `BBD_SRC` at the 3.10 `drivers/sensorhub/brcm/bbdpl`
directory:

    make BBD_SRC=/home/alexis/Projects/experimentals/android_kernel_samsung_universal5433/drivers/sensorhub/brcm/bbdpl

## Firmware

    ./extract_patch.py -o /vendor/firmware/bbd_patch.bin

## Kernel requirements

- `CONFIG_SPI_SPIDEV=y`  → `/dev/spidev0.0` (DT: `&spi_0` with `rohm,dh2228fv`)
- `CONFIG_INPUT_UINPUT=y` → `/dev/uinput`
- libgpiod (with gpiochip line labels or raw offsets for gpa1-7, gpr3-7, gpf5-2)
