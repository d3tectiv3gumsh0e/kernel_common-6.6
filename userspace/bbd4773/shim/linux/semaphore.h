#ifndef _BBDSHIM_LINUX_SEMAPHORE_H_
#define _BBDSHIM_LINUX_SEMAPHORE_H_
#include <pthread.h>
typedef pthread_mutex_t struct_semaphore;
#define sema_init(s,v) pthread_mutex_init(s,NULL)
#define down(s) pthread_mutex_lock(s)
#define up(s) pthread_mutex_unlock(s)
#endif
