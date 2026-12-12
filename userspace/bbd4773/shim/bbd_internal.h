/* Minimal userspace replacement for the 3.10 bbd_internal.h.
 * The transport files only need the engine forward-declarations and a few
 * constants from the original; everything else is kernel-only. */
#ifndef BBD_INTERNAL_H__
#define BBD_INTERNAL_H__
#include <linux/types.h>
#include <linux/kernel.h>
#include "bbd.h"
#include "bbd_ifc.h"
#include "bbd_engine.h"

#define BBD_MAX_DATA_SIZE 4096
#define BBD_MAX_FREED_NUM 10
#define BBD_PACKET_TIMEOUT 1000
#define BBD_DEVICE_MAJOR 239

enum {
    BBD_MINOR_SENSOR=0, BBD_MINOR_CONTROL=1, BBD_MINOR_PACKET=2,
    BBD_MINOR_RELIABLE=3, BBD_MINOR_PATCH=4, BBD_MINOR_SSI_SPI_DEBUG=5,
    BBD_DEVICE_INDEX
};

struct bbd_buffer {
    unsigned int count, tout_cnt;
    unsigned char *pbuff;
    int buff_size;
};
#define BBD_BUFFER_SIZE 1024
struct bbd_qitem {
    struct bbd_qitem *next;
    unsigned short len, lenUsed;
    unsigned char data[BBD_BUFFER_SIZE];
};
#define QITEM_OVERHEAD (sizeof(struct bbd_qitem)-BBD_BUFFER_SIZE)
struct bbd_queue {
    unsigned int count, tout_cnt;
    struct bbd_qitem *qhead, *qtail;
};
struct bbd_device {
    struct BbdEngine bbd_engine;
    void *bbd_ptr[BBD_DEVICE_INDEX];
    int sio_type;
    unsigned int hw_rev;
    bool db, shmd;
    unsigned long jiffies_to_wake;
};
extern struct bbd_device *gpbbd_dev;
struct bbd_base { struct bbd_queue txq; struct bbd_buffer rxb; const char *name; };

struct BbdEngine *bbd_engine(void);
struct bbd_base *bbd_packet_ptr_base(void);
void *bbd_alloc(unsigned long size);
#define bbd_calloc bbd_alloc
ssize_t bbd_on_read(int minor, const unsigned char *pbuff, size_t size);
ssize_t bbd_on_write(int minor, const unsigned char *pbuff, size_t size);

void bbd_free(void *p);
int bbd_base_reinit(int minor);
#define dprint(fmt,...) do{}while(0)
#define BBD_SERIAL_SPI 0
#define BBD_SERIAL_TTY 1
#endif

#ifndef FUNC
#define FUNC() do{}while(0)
#define FUNI(x) do{}while(0)
#define FUNSI(f,l) do{}while(0)
#endif
