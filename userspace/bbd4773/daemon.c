/*
 * bbd4773 — BCM4773 sensor hub userspace daemon
 *
 * Kernel transport only: /dev/spidev0.0 + sysfs GPIO lines. The Broadcom BBD
 * state machine (firmware patch upload, transport framing, sensor packet
 * parsing) runs here in userspace. Decoded packets are injected to Android
 * through /dev/uinput.
 *
 * BCM4773 BBD protocol framing (from Broadcom transport_layer_c.c):
 *
 *   |ESC(0xB0)|SOP(0x00)|<ESCAPED DATA>|ESC(0xB0)|EOP(0x01)|
 *
 *   ESCAPED DATA = |SEQ_ID(1B)|CRC8(1B)|CRCED_DATA(...)|
 *
 *   CRCED_DATA = |SIZE(1B LSB)|FLAGS(1B)|FLAGS_DETAILS(1B)|PAYLOAD(...)|
 *
 *   FLAGS (bitmask):
 *     FLAG_PACKET_ACK     = 1<<0
 *     FLAG_RELIABLE_PACKET= 1<<1
 *     FLAG_SIZE_EXTENDED  = 1<<6   (SIZE MSB in FLAGS_DETAILS)
 *
 *   Escape sequences inside ESCAPED DATA:
 *     0xB0(ESCAPE) -> 0xB0 0x03
 *     0x00(SOP)    -> 0xB0 0x01
 *     0x01(EOP)    -> 0xB0 0x02
 *     0x11(XON)    -> 0xB0 0x04
 *     0x13(XOFF)   -> 0xB0 0x05
 */

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <linux/input.h>
#include <linux/spi/spidev.h>
#include <linux/uinput.h>
#include <dirent.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_SPI     "/dev/spidev0.0"
#define DEFAULT_PATCH   "/vendor/firmware/bbd_patch.bin"
#define BBD_MAX_DATA_SIZE 4096

/* Protocol constants from transport_layer_c.c */
#define ESCAPE_CHARACTER    0xB0
#define SOP_CHARACTER       0x00
#define EOP_CHARACTER       0x01
#define ESCAPED_ESCAPE      0x03
#define ESCAPED_XON         0x04
#define ESCAPED_XOFF        0x05
#define ESCAPED_SOP         0x01
#define ESCAPED_EOP         0x02

/* Flag bits */
#define FLAG_PACKET_ACK     (1<<0)
#define FLAG_RELIABLE_PACKET (1<<1)
#define FLAG_SIZE_EXTENDED  (1<<6)

/* Sensor usage IDs from Broadcom */
#define SENSOR_USAGE_ACCEL_X  0x01
#define SENSOR_USAGE_ACCEL_Y  0x02
#define SENSOR_USAGE_ACCEL_Z  0x03
#define SENSOR_USAGE_GYRO_X   0x04
#define SENSOR_USAGE_GYRO_Y   0x05
#define SENSOR_USAGE_GYRO_Z   0x06
#define SENSOR_USAGE_MAG_X    0x07
#define SENSOR_USAGE_MAG_Y    0x08
#define SENSOR_USAGE_MAG_Z    0x09

static const char *spi_path = DEFAULT_SPI;
static const char *patch_path = DEFAULT_PATCH;
static const char *gpio_chip = NULL;
static int mcu_req_line = 7;   /* gpa1-7 */
static int host_req_line = 7;  /* gpr3-7 */
static int nreset_line = 2;    /* gpf5-2 */
static volatile int running = 1;

static int spi_fd = -1;
static int uinput_fd = -1;
static int mcu_req_fd = -1;

/* ---- Forward declarations ------------------------------------------- */
static int spi_read_write(const unsigned char *tx, unsigned char *rx, uint32_t len);

/* ---- SPI transport --------------------------------------------------- */
static int spi_init(const char *path)
{
    uint8_t mode = SPI_MODE_0, bits = 8;
    uint32_t speed = 1000000;
    spi_fd = open(path, O_RDWR);
    if (spi_fd < 0) { perror("open spidev"); return -1; }
    if (ioctl(spi_fd, SPI_IOC_WR_MODE, &mode) < 0 ||
        ioctl(spi_fd, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0 ||
        ioctl(spi_fd, SPI_IOC_WR_MAX_SPEED_HZ, &speed) < 0) {
        perror("spidev setup"); return -1;
    }
    return 0;
}

int bbd_user_spi_write(const unsigned char *buf, unsigned long len)
{
    struct spi_ioc_transfer tr = {
        .tx_buf = (unsigned long)buf, .rx_buf = 0,
        .len = (uint32_t)len, .speed_hz = 1000000,
        .bits_per_word = 8, .delay_usecs = 10,
    };
    return ioctl(spi_fd, SPI_IOC_MESSAGE(1), &tr) < 0 ? -1 : (int)len;
}

static int spi_read_write(const unsigned char *tx, unsigned char *rx, uint32_t len)
{
    struct spi_ioc_transfer tr = {
        .tx_buf = (unsigned long)tx,
        .rx_buf = (unsigned long)rx,
        .len = len,
        .speed_hz = 1000000,
        .bits_per_word = 8,
        .delay_usecs = 10,
    };
    return ioctl(spi_fd, SPI_IOC_MESSAGE(1), &tr);
}

/* ---- GPIO control lines (sysfs, no libgpiod dependency) -------------- */
static int gpio_write(const char *chip, int line, int value)
{
    char path[128], buf[8];
    snprintf(path, sizeof(path), "/sys/class/gpio/gpio%d/value", line);
    int fd = open(path, O_WRONLY);
    if (fd < 0) { /* try export first */
        int e = open("/sys/class/gpio/export", O_WRONLY);
        if (e >= 0) { snprintf(buf, sizeof(buf), "%d", line); write(e, buf, strlen(buf)); close(e); }
        usleep(100000);
        fd = open(path, O_WRONLY);
    }
    if (fd < 0) { fprintf(stderr, "gpio%d: %s\n", line, strerror(errno)); return -1; }
    snprintf(buf, sizeof(buf), "%d\n", value ? 1 : 0);
    write(fd, buf, strlen(buf)); close(fd);
    return 0;
}

static int gpio_read_fd(const char *chip, int line)
{
    char path[128];
    snprintf(path, sizeof(path), "/sys/class/gpio/gpio%d/value", line);
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        int e = open("/sys/class/gpio/export", O_WRONLY);
        char buf[16];
        if (e >= 0) { snprintf(buf, sizeof(buf), "%d", line); write(e, buf, strlen(buf)); close(e); }
        usleep(100000);
        fd = open(path, O_RDONLY);
    }
    if (fd < 0) { fprintf(stderr, "gpio%d: %s\n", line, strerror(errno)); return -1; }
    return fd;
}

static int gpio_init(void)
{
    /* Exynos5433 global GPIO numbers:
     * gpa1-7 -> bank A offset 7  = 1*8 + 7 = 15  (alive bank base 0)
     * gpr3-7 -> R bank: needs base from /sys/class/gpio/gpiochipN/base;
     * gpf5-2 -> F bank likewise. Resolve bases from gpiochip labels. */
    int alive_base = -1, peric_base = -1, fsys_base = -1;
    DIR *d = opendir("/sys/class/gpio");
    struct dirent *de;
    if (d) {
        while ((de = readdir(d))) {
            if (strncmp(de->d_name, "gpiochip", 8)) continue;
            char p[160]; FILE *f; char label[64];
            snprintf(p,sizeof(p),"/sys/class/gpio/%s/label",de->d_name);
            f=fopen(p,"r"); if(!f) continue;
            if (!fgets(label,sizeof(label),f)) { fclose(f); continue; } fclose(f);
            snprintf(p,sizeof(p),"/sys/class/gpio/%s/base",de->d_name);
            f=fopen(p,"r"); if(!f) continue;
            int base=-1; fscanf(f,"%d",&base); fclose(f);
            if (!strncmp(label,"gpa1",4)) alive_base=base;
            else if (!strncmp(label,"gpr3",4)) peric_base=base;
            else if (!strncmp(label,"gpf5",4)) fsys_base=base;
        }
        closedir(d);
    }
    if (alive_base<0) alive_base=0;
    if (peric_base<0) peric_base=0;
    if (fsys_base<0) fsys_base=0;
    mcu_req_line = alive_base + 7;
    host_req_line = peric_base + 7;
    nreset_line = fsys_base + 2;
    printf("bbd4773: GPIO mcu_req=%d host_req=%d nreset=%d\n",
           mcu_req_line, host_req_line, nreset_line);

    /* HOST_REQ/NRESET outputs; MCU_REQ input with falling edge. */
    gpio_write(NULL, host_req_line, 0);
    gpio_write(NULL, nreset_line, 0);
    mcu_req_fd = gpio_read_fd(NULL, mcu_req_line);
    return mcu_req_fd >= 0 ? 0 : -1;
}

static void mcu_reset(void)
{
    gpio_write(NULL, nreset_line, 0);
    usleep(10000);
    gpio_write(NULL, nreset_line, 1);
    usleep(100000);
}

/* ---- Firmware patch upload ------------------------------------------- */
static int upload_patch(void)
{
    FILE *f = fopen(patch_path, "rb");
    if (!f) { perror("open patch"); return -1; }
    unsigned char buf[BBD_MAX_DATA_SIZE];
    size_t n;
    printf("bbd4773: uploading patch from %s\n", patch_path);

    /* Initial sync / patch-download command */
    unsigned char cmd[8] = { 0xD1, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
    unsigned char rx[8];
    spi_read_write(cmd, rx, sizeof(cmd));

    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (bbd_user_spi_write(buf, n) < 0) { fclose(f); return -1; }
    }
    fclose(f);
    printf("bbd4773: patch upload complete\n");
    return 0;
}

/* ---- CRC8 ------------------------------------------------------------ */
static uint8_t crc8_update(uint8_t crc, uint8_t data)
{
    crc ^= data;
    for (int i = 0; i < 8; i++) {
        if (crc & 1)
            crc = (crc >> 1) ^ 0x07;
        else
            crc >>= 1;
    }
    return crc;
}

/* ---- Packet unescaping --------------------------------------------- */
/* Returns unescaped length, or -1 on error */
static int bbd_unescape(const unsigned char *src, unsigned char *dst, unsigned int maxlen)
{
    unsigned int i = 0, j = 0;
    while (i < maxlen && j < BBD_MAX_DATA_SIZE) {
        unsigned char c = src[i++];
        if (c == ESCAPE_CHARACTER && i < maxlen) {
            unsigned char esc = src[i++];
            switch (esc) {
            case ESCAPED_ESCAPE: c = ESCAPE_CHARACTER; break;
            case ESCAPED_SOP:    c = SOP_CHARACTER; break;
            case ESCAPED_EOP:    c = EOP_CHARACTER; break;
            case ESCAPED_XON:    c = 0x11; break;
            case ESCAPED_XOFF:   c = 0x13; break;
            default: return -1; /* bad escape */
            }
        }
        dst[j++] = c;
    }
    return j;
}

/* ---- BBD packet parsing -------------------------------------------- */
/* Returns payload length, or -1 on error */
static int bbd_parse_packet(const unsigned char *raw, unsigned int rawlen,
                            unsigned char *payload, unsigned int maxpayload,
                            unsigned short *flags_out)
{
    /* Expect: |ESC(0xB0)|SOP(0x00)|<ESCAPED DATA>|ESC(0xB0)|EOP(0x01)| */
    unsigned int i = 0;
    if (raw[i] != ESCAPE_CHARACTER || i+1 >= rawlen) return -1;
    i++;
    if (raw[i] != SOP_CHARACTER) return -1;
    i++;

    /* Collect unescaped data until ESC|EOP */
    unsigned char unesc[BBD_MAX_DATA_SIZE];
    int unesc_len = bbd_unescape(&raw[i], unesc, rawlen - i);
    if (unesc_len < 0) return -1;

    /* Find ESC|EOP at end */
    if (unesc_len < 5) return -1; /* min: SEQ_ID CRC SIZE FLAGS FLAGS_DETAILS */
    if (unesc[unesc_len-2] != ESCAPE_CHARACTER || unesc[unesc_len-1] != EOP_CHARACTER)
        return -1;
    unesc_len -= 2; /* strip ESC|EOP */

    /* Parse: |SEQ_ID|CRC|CRCED_DATA| */
    unsigned int pos = 0;
    unsigned char seq_id = unesc[pos++];
    unsigned char crc_byte = unesc[pos++];

    /* CRCED_DATA: |SIZE|FLAGS|FLAGS_DETAILS|PAYLOAD| */
    unsigned char size = unesc[pos++];
    unsigned char flags = unesc[pos++];
    unsigned char flags_detail = 0;
    if (flags & FLAG_SIZE_EXTENDED) {
        flags_detail = unesc[pos++];
    }
    unsigned int payload_len = size;
    if (flags & FLAG_SIZE_EXTENDED) {
        payload_len |= ((unsigned int)flags_detail & 0xFF) << 8;
    }

    if (pos + payload_len > (unsigned int)unesc_len) return -1;

    /* Verify CRC over CRCED_DATA */
    uint8_t c = 0;
    for (unsigned int k = pos; k < pos + payload_len; k++)
        c = crc8_update(c, unesc[k]);
    if (c != crc_byte) return -1;

    if (payload_len > maxpayload) return -1;
    memcpy(payload, &unesc[pos], payload_len);
    *flags_out = flags;

    return (int)payload_len;
}

/* ---- uinput ---------------------------------------------------------- */
static int uinput_init(void)
{
    struct uinput_setup usetup;
    uinput_fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (uinput_fd < 0) { perror("open uinput"); return -1; }
    ioctl(uinput_fd, UI_SET_EVBIT, EV_ABS);
    ioctl(uinput_fd, UI_SET_ABSBIT, ABS_X);
    ioctl(uinput_fd, UI_SET_ABSBIT, ABS_Y);
    ioctl(uinput_fd, UI_SET_ABSBIT, ABS_Z);
    memset(&usetup, 0, sizeof(usetup));
    usetup.id.bustype = BUS_SPI;
    usetup.id.vendor = 0x4773;
    usetup.id.product = 0x0001;
    strncpy(usetup.name, "bcm4773-accel", sizeof(usetup.name)-1);
    if (ioctl(uinput_fd, UI_DEV_SETUP, &usetup) < 0 ||
        ioctl(uinput_fd, UI_DEV_CREATE) < 0) {
        perror("uinput setup"); return -1;
    }
    return 0;
}

static void publish_sample(int16_t x, int16_t y, int16_t z)
{
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    gettimeofday(&ev.time, NULL);
    ev.type = EV_ABS; ev.code = ABS_X; ev.value = x;
    write(uinput_fd, &ev, sizeof(ev));
    ev.code = ABS_Y; ev.value = y;
    write(uinput_fd, &ev, sizeof(ev));
    ev.code = ABS_Z; ev.value = z;
    write(uinput_fd, &ev, sizeof(ev));
    ev.type = EV_SYN; ev.code = SYN_REPORT; ev.value = 0;
    write(uinput_fd, &ev, sizeof(ev));
}

/* ---- Main loop ------------------------------------------------------- */
static void sig_handler(int sig) { (void)sig; running = 0; }

void bbd4773_init_device(void)
{
    /* Placeholder for any one-time device initialization.
     * The BCM4773 device is configured via GPIO reset and SPI commands
     * in main(). This function exists for API compatibility. */
}

int main(int argc, char **argv)
{
    static const struct option opts[] = {
        {"spi",      required_argument, NULL, 's'},
        {"patch",    required_argument, NULL, 'p'},
        {"gpio-chip",required_argument, NULL, 'g'},
        {"help",     no_argument,       NULL, 'h'},
    };
    int c;
    while ((c = getopt_long(argc, argv, "s:p:g:h", opts, NULL)) != -1) {
        switch (c) {
        case 's': spi_path = optarg; break;
        case 'p': patch_path = optarg; break;
        case 'g': gpio_chip = optarg; break;
        case 'h':
            printf("usage: bbd4773 [-s spidev] [-p patch.bin] [-g gpiochip]\n");
            return 0;
        default: return 1;
        }
    }
    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);

    extern void bbd4773_init_device(void);
    bbd4773_init_device();
    if (spi_init(spi_path) < 0 || gpio_init() < 0 || uinput_init() < 0)
        return 1;

    mcu_reset();
    if (upload_patch() < 0)
        return 1;

    printf("bbd4773: entering BBD packet loop\n");
    unsigned char tx[BBD_MAX_DATA_SIZE];
    unsigned char rx[BBD_MAX_DATA_SIZE];
    unsigned char payload[BBD_MAX_DATA_SIZE];

    while (running) {
        /* Wait for MCU_REQ (host attention) */
        struct pollfd pfd = { .fd = mcu_req_fd, .events = POLLPRI | POLLIN };
        int pr = poll(&pfd, 1, 200);
        if (pr <= 0) continue;

        char dummy[8];
        lseek(mcu_req_fd, 0, SEEK_SET);
        read(mcu_req_fd, dummy, sizeof(dummy));

        /* Send SPI read command: 0xA0 0xD1 0x21 0x00 */
        memset(tx, 0, sizeof(tx));
        tx[0] = 0xA0; tx[1] = 0xD1; tx[2] = 0x21; tx[3] = 0x00;
        memset(rx, 0, sizeof(rx));
        if (spi_read_write(tx, rx, sizeof(rx)) < 0) continue;

        /* Parse BBD packets from received data */
        unsigned int pos = 0;
        while (pos + 2 < sizeof(rx)) {
            unsigned short flags;
            int plen = bbd_parse_packet(&rx[pos], sizeof(rx) - pos,
                                        payload, sizeof(payload), &flags);
            if (plen < 0) break;

            pos += (unsigned int)plen;

            /* Extract sensor data from payload.
             * BCM4773 sensor data format:
             *   |USAGE(1B)|DATA(2B LE)|...repeated...
             */
            unsigned int pp = 0;
            int16_t accel_x = 0, accel_y = 0, accel_z = 0;

            while (pp + 3 <= (unsigned int)plen) {
                unsigned char usage = payload[pp++];
                int16_t val = (int16_t)((payload[pp+1] << 8) | payload[pp]);
                pp += 2;

                switch (usage) {
                case SENSOR_USAGE_ACCEL_X: accel_x = val; break;
                case SENSOR_USAGE_ACCEL_Y: accel_y = val; break;
                case SENSOR_USAGE_ACCEL_Z: accel_z = val; break;
                default: break; /* ignore gyro/mag/other for now */
                }
            }

            if (accel_x || accel_y || accel_z)
                publish_sample(accel_x, accel_y, accel_z);
        }
    }

    ioctl(uinput_fd, UI_DEV_DESTROY);
    close(uinput_fd);
    if (mcu_req_fd >= 0) close(mcu_req_fd);
    close(spi_fd);
    return 0;
}
