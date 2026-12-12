#ifndef _BBDSHIM_LINUX_LIST_H_
#define _BBDSHIM_LINUX_LIST_H_
#include <stddef.h>
struct list_head { struct list_head *next, *prev; };
#define LIST_HEAD_INIT(name) { &(name), &(name) }
#define LIST_HEAD(name) struct list_head name = LIST_HEAD_INIT(name)
static inline void INIT_LIST_HEAD(struct list_head *l){l->next=l->prev=l;}
static inline void list_add(struct list_head *n,struct list_head *h){n->next=h->next;n->prev=h;h->next->prev=n;h->next=n;}
static inline void list_add_tail(struct list_head *n,struct list_head *h){n->next=h;n->prev=h->prev;h->prev->next=n;h->prev=n;}
static inline void list_del(struct list_head *n){n->next->prev=n->prev;n->prev->next=n->next;n->next=n->prev=NULL;}
static inline int list_empty(const struct list_head *h){return h->next==h;}
#define list_entry(p,t,m) container_of(p,t,m)
#define list_for_each_entry(pos,head,member) \
  for(pos=list_entry((head)->next,typeof(*pos),member);&pos->member!=(head);pos=list_entry(pos->member.next,typeof(*pos),member))
#endif
