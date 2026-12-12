#ifndef _BBDSHIM_LINUX_KERNEL_H_
#define _BBDSHIM_LINUX_KERNEL_H_
#include <linux/types.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <limits.h>
#include <sys/time.h>
#include <unistd.h>
#include <errno.h>
#define printk(fmt,...) printf(fmt,##__VA_ARGS__)
#define pr_info(fmt,...) printf(fmt,##__VA_ARGS__)
#define pr_err(fmt,...)  fprintf(stderr,fmt,##__VA_ARGS__)
#define KERN_INFO ""
#define KERN_ERR  ""
#define KERN_DEBUG ""
#define KERN_WARNING ""
#define BUG_ON(x) assert(!(x))
#define WARN_ON(x) (void)(x)
#define container_of(ptr,type,member) ((type*)((char*)(ptr)-offsetof(type,member)))
#define min(a,b) ((a)<(b)?(a):(b))
#define max(a,b) ((a)>(b)?(a):(b))
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
#define ALIGN(x,a) (((x)+(a)-1)&~((a)-1))
#define likely(x)   __builtin_expect(!!(x),1)
#define unlikely(x) __builtin_expect(!!(x),0)
#define msleep(x) usleep((x)*1000)
extern unsigned long jiffies;
static inline unsigned long msecs_to_jiffies(unsigned long m){ return m; }
static inline unsigned int jiffies_to_msecs(unsigned long j){ return (unsigned int)j; }

static inline unsigned long copy_from_user(void *d,const void *s,unsigned long n){ memcpy(d,s,n); return 0; }
static inline unsigned long copy_to_user(void *d,const void *s,unsigned long n){ memcpy(d,s,n); return 0; }
#ifndef EINVAL
#define EINVAL 22
#endif
#endif
