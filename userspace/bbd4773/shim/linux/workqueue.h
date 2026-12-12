#ifndef _BBDSHIM_LINUX_WORKQUEUE_H_
#define _BBDSHIM_LINUX_WORKQUEUE_H_
#include <linux/types.h>
struct work_struct { void (*func)(struct work_struct *); void *data; };
struct delayed_work { struct work_struct work; };
#define INIT_DELAYED_WORK(w,f) do{ (w)->work.func=(f); }while(0)
#define cancel_delayed_work(w) do{}while(0)
#define schedule_delayed_work(w,t) do{if((w)->work.func)(w)->work.func(&(w)->work);}while(0)
#define to_delayed_work(w) ((struct delayed_work*)(w))
#define DECLARE_WORK(n,f) struct work_struct n = { f, NULL }
#define INIT_WORK(w,f) do{(w)->func=(f);}while(0)
#define schedule_work(w) do{if((w)->func)(w)->func(w);}while(0)
struct workqueue_struct { int dummy; };
static inline struct workqueue_struct *create_singlethread_workqueue(const char *n){static struct workqueue_struct q; (void)n; return &q;}
static inline int queue_work(struct workqueue_struct *q,struct work_struct *w){(void)q; if(w->func)w->func(w); return 1;}
static inline int cancel_delayed_work_sync(void *w){(void)w;return 0;}
static inline void flush_workqueue(struct workqueue_struct *q){(void)q;}
static inline void destroy_workqueue(struct workqueue_struct *q){(void)q;}
#endif

static inline int queue_delayed_work(struct workqueue_struct *q, struct delayed_work *w, unsigned long d){(void)q;(void)d; if(w->work.func)w->work.func(&w->work); return 1;}
static inline int mutex_is_locked(struct mutex *m){(void)m;return 0;}
