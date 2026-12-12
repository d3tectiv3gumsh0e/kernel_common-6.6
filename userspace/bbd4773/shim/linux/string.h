#ifndef _BBDSHIM_LINUX_STRING_H_
#define _BBDSHIM_LINUX_STRING_H_
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
static inline int bbd_snprintf(char *d,size_t n,const char *f,...) { va_list a; va_start(a,f); int r=vsnprintf(d,n,f,a); va_end(a); return r; }
#endif
