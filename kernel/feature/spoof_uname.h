#ifndef __KSU_H_SPOOF_UNAME
#define __KSU_H_SPOOF_UNAME

#include <linux/compiler_types.h>

int ksu_handle_spoof_uname(void __user **arg);
void ksu_restore_spoofed_uname(void);

#endif
