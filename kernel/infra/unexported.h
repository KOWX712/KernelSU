#ifndef __KSU_INFRA_UNEXPORTED_H
#define __KSU_INFRA_UNEXPORTED_H

/*
 * Kernel symbols referenced by KernelSU that are not exported via
 * EXPORT_SYMBOL on modern Linux kernels (6.x / 7.x). They are resolved at
 * module init via kallsyms (bootstrapped with a temporary kprobe) and invoked
 * through static_call slots (IBT-safe on CONFIG_X86_KERNEL_IBT=y kernels).
 */

#include <linux/cred.h>
#include <linux/fs.h>
#include <linux/fs_struct.h>
#include <linux/fsnotify_backend.h>
#include <linux/kallsyms.h>
#include <linux/mm.h>
#include <linux/nsfs.h>
#include <linux/pid.h>
#include <linux/proc_ns.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/sched/user.h>
#include <linux/syscalls.h>
#include <linux/task_work.h>
#include <linux/tracepoint.h>
#include <linux/types.h>
#include <linux/uaccess.h>
#include <linux/version.h>

#include "infra/static_call.h"

/* Prototypes for internal kernel functions without public header declarations. */
extern int path_mount(const char *dev_name, struct path *path, const char *type_page, unsigned long flags,
                      void *data_page);
extern int path_umount(struct path *path, int flags);
extern void ext4_unregister_sysfs(struct super_block *sb);
extern void seccomp_filter_release(struct task_struct *tsk);

/* IBT-safe static_call declarations for unexported kernel functions. */
KSU_DECLARE_STATIC_CALL(ksu_sc_find_task_by_vpid, find_task_by_vpid);
KSU_DECLARE_STATIC_CALL(ksu_sc_copy_to_kernel_nofault, copy_to_kernel_nofault);
KSU_DECLARE_STATIC_CALL(ksu_sc_ns_get_path, ns_get_path);
KSU_DECLARE_STATIC_CALL(ksu_sc_set_fs_pwd, set_fs_pwd);
KSU_DECLARE_STATIC_CALL(ksu_sc_task_work_add, task_work_add);
KSU_DECLARE_STATIC_CALL(ksu_sc_strncpy_from_user_nofault, strncpy_from_user_nofault);
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 14, 0)
KSU_DECLARE_STATIC_CALL(ksu_sc_dentry_open_nonotify, dentry_open_nonotify);
#endif
KSU_DECLARE_STATIC_CALL(ksu_sc_get_mm_exe_file, get_mm_exe_file);
KSU_DECLARE_STATIC_CALL(ksu_sc_alloc_uid, alloc_uid);
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 14, 0)
KSU_DECLARE_STATIC_CALL(ksu_sc_set_cred_ucounts, set_cred_ucounts);
#endif
KSU_DECLARE_STATIC_CALL(ksu_sc_seccomp_filter_release, seccomp_filter_release);
KSU_DECLARE_STATIC_CALL(ksu_sc_kallsyms_lookup_size_offset, kallsyms_lookup_size_offset);
KSU_DECLARE_STATIC_CALL(ksu_sc_change_pid, change_pid);
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 15, 0)
KSU_DECLARE_STATIC_CALL(ksu_sc_free_pids, free_pids);
#endif
KSU_DECLARE_STATIC_CALL(ksu_sc_path_mount, path_mount);
KSU_DECLARE_STATIC_CALL(ksu_sc_path_umount, path_umount);
KSU_DECLARE_STATIC_CALL(ksu_sc_fsnotify_destroy_group, fsnotify_destroy_group);

#define ksu_find_task_by_vpid KSU_STATIC_CALL(ksu_sc_find_task_by_vpid)
#define ksu_copy_to_kernel_nofault KSU_STATIC_CALL(ksu_sc_copy_to_kernel_nofault)
#define ksu_ns_get_path KSU_STATIC_CALL(ksu_sc_ns_get_path)
#define ksu_set_fs_pwd KSU_STATIC_CALL(ksu_sc_set_fs_pwd)
#define ksu_task_work_add KSU_STATIC_CALL(ksu_sc_task_work_add)
#define ksu_strncpy_from_user_nofault KSU_STATIC_CALL(ksu_sc_strncpy_from_user_nofault)
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 14, 0)
#define ksu_dentry_open_nonotify KSU_STATIC_CALL(ksu_sc_dentry_open_nonotify)
#endif
#define ksu_get_mm_exe_file KSU_STATIC_CALL(ksu_sc_get_mm_exe_file)
#define ksu_alloc_uid KSU_STATIC_CALL(ksu_sc_alloc_uid)
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 14, 0)
#define ksu_set_cred_ucounts KSU_STATIC_CALL(ksu_sc_set_cred_ucounts)
#endif
#define ksu_seccomp_filter_release KSU_STATIC_CALL(ksu_sc_seccomp_filter_release)
#define ksu_kallsyms_lookup_size_offset KSU_STATIC_CALL(ksu_sc_kallsyms_lookup_size_offset)
#define ksu_change_pid KSU_STATIC_CALL(ksu_sc_change_pid)
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 15, 0)
#define ksu_free_pids KSU_STATIC_CALL(ksu_sc_free_pids)
#endif
#define ksu_path_mount KSU_STATIC_CALL(ksu_sc_path_mount)
#define ksu_path_umount KSU_STATIC_CALL(ksu_sc_path_umount)
#define ksu_fsnotify_destroy_group KSU_STATIC_CALL(ksu_sc_fsnotify_destroy_group)

/* Optional/lazy helper: ext4 may be built as a module or absent. */
int ksu_ext4_unregister_sysfs_call(struct super_block *sb);

/* Resolved data symbols. */
extern rwlock_t *ksu_tasklist_lock;
extern struct mm_struct *ksu_init_mm;
extern const struct proc_ns_operations *ksu_mntns_operations;
extern struct tracepoint *ksu_tp_sys_enter;
extern struct tracepoint *ksu_tp_sys_exit;
extern struct tracepoint *ksu_tp_sched_process_exec;
extern struct tracepoint *ksu_tp_sched_process_exit;

/*
 * Drop-in replacements for arch-prefixed syscall entry points
 * (__x64_sys_close / __arm64_sys_close / etc.), invoked via static_call.
 */
long ksu_sys_close_impl(int fd);
long ksu_sys_setns_impl(int fd, int flags);
long ksu_sys_unshare_impl(unsigned long flags);

/* Resolve all required unexported symbols; returns 0 on success or -errno. */
int ksu_init_unexported_symbols(void);

#endif /* __KSU_INFRA_UNEXPORTED_H */
