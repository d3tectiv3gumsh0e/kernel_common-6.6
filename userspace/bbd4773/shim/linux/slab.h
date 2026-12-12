#ifndef _BBDSHIM_LINUX_SLAB_H_
#define _BBDSHIM_LINUX_SLAB_H_
#include <stdlib.h>
#define kmalloc(s,f) malloc(s)
#define kzalloc(s,f) calloc(1,s)
#define kfree(p) free(p)
#define GFP_KERNEL 0
#define GFP_ATOMIC 0
#endif
