#ifndef __KSU_CORE_UNLOAD_H
#define __KSU_CORE_UNLOAD_H

#include <linux/init.h>
#include <linux/types.h>

int __init ksu_unload_init(void);
void ksu_unload_exit(void);

void ksu_unload_begin(void);
bool ksu_is_unloading(void);

int ksu_unload_enter(void);
void ksu_unload_exit_section(int idx);

void ksu_unload_drain(void);

#endif /* __KSU_CORE_UNLOAD_H */
