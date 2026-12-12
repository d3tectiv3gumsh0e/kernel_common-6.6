/*
 * Userspace glue for Broadcom's BBD transport engine.
 * Replaces kernel workqueues/timers with pthreads and clock_gettime, and
 * provides the callbacks the BBD engine uses to send/receive SPI frames.
 */
#include <linux/kernel.h>
#include <linux/types.h>
#include "bbd_internal.h"
#include "bbd_ifc.h"
#include "bbd_engine.h"
#include "bbd_bridge_c.h"
#include "transport_layer_c.h"

/* The transport layer calls these through struct sITransportLayerCb.
 * We wire them to the daemon's SPI writer and GPIO IRQ reader. */
int bbd_user_spi_write(const unsigned char *buf, unsigned long len);
int bbd_user_spi_read(unsigned char *buf, unsigned long len);
void bbd_user_irq_wait(void);

static void user_on_data_to_send(struct sITransportLayerCb *cb,
                                 unsigned char *data, unsigned long size)
{
    (void)cb;
    bbd_user_spi_write(data, size);
}

static void user_on_timer_set(struct sITransportLayerCb *cb, long ms)
{
    (void)cb; (void)ms;
    /* Timer management is handled by the daemon's event loop. */
}

static unsigned long user_on_time_ms(struct sITransportLayerCb *cb)
{
    (void)cb;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

void bbd_user_transport_init_callbacks(struct sITransportLayerCb *cb)
{
    cb->OnDataToSend = user_on_data_to_send;
    cb->OnTimerSet    = user_on_timer_set;
    cb->OnTimeMsRequest      = user_on_time_ms;
}

/* ---- Missing kernel-side BBD callbacks, implemented in userspace ------ */
#include <string.h>

ssize_t bbd_on_read(int minor, const unsigned char *pbuff, size_t size)
{
    (void)minor; (void)pbuff; (void)size;
    /* Control-message sink. The daemon's main loop handles sensor packets
     * directly; the engine's control strings are debug-only. */
    return (ssize_t)size;
}

/* The 3.10 ssi_spi driver calls bbd_ssi_spi_send() to push a framed packet
 * out through the SSI/SPI slave. Route it to our spidev transfer. */
ssize_t bbd_ssi_spi_send(unsigned char *buf, int count)
{
    return bbd_user_spi_write(buf, (unsigned long)count);
}

ssize_t bbd_tty_send(unsigned char *buf, int count)
{
    (void)buf; (void)count;
    return -1; /* TTY transport not used on trelte */
}

/* Broadcom's debug macros call bbd_debug_print in some builds. */
void bbd_debug_print(const char *fmt, ...) { (void)fmt; }

/* Stub for the patch device read: daemon loads firmware from a file. */
ssize_t bbd_patch_read(const char *buf, size_t size, unsigned long *ppos)
{
    (void)buf; (void)size; (void)ppos;
    return 0;
}

/* Allocation and global device state normally provided by bbd_common.c. */
struct bbd_device *gpbbd_dev;
static struct bbd_device the_bbd_device;

void *bbd_alloc(unsigned long size) { return calloc(1, size); }
void bbd_free(void *p) { free(p); }

ssize_t bbd_sensor_write_internal(const char *data, size_t size)
{
    (void)data;
    return (ssize_t)size;
}

void bbd4773_init_device(void)
{
    memset(&the_bbd_device, 0, sizeof(the_bbd_device));
    gpbbd_dev = &the_bbd_device;
}
