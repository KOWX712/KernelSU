#ifndef __KSU_H_TINY_SULOG
#define __KSU_H_TINY_SULOG

#include <linux/compiler_types.h>
#include <linux/types.h>

void tiny_sulog_init_heap(void);
void tiny_sulog_exit_heap(void);
void write_sulog(uint8_t sym);
int send_sulog_dump(void __user *uptr);

#endif
