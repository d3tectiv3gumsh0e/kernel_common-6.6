#ifndef _BBDSHIM_LINUX_MUTEX_H_
#define _BBDSHIM_LINUX_MUTEX_H_
#include <pthread.h>
/* The BBD headers declare `struct mutex lock;` so we must define a tag. */
struct mutex { pthread_mutex_t m; };
static inline void mutex_init(struct mutex *x){ pthread_mutex_init(&x->m,NULL); }
static inline void mutex_lock(struct mutex *x){ pthread_mutex_lock(&x->m); }
static inline void mutex_unlock(struct mutex *x){ pthread_mutex_unlock(&x->m); }
static inline void mutex_destroy(struct mutex *x){ pthread_mutex_destroy(&x->m); }
#define DEFINE_MUTEX(n) struct mutex n
#endif
