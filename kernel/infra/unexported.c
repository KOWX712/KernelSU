#include <linux/errno.h>
#include <linux/init.h>
#include <linux/mutex.h>
#include <linux/printk.h>

#include "klog.h" // IWYU pragma: keep
#include "infra/symbol_resolver.h"
#include "infra/unexported.h"
#include "util.h"

#define KSU_STR_(x) #x
#define KSU_STR(x) KSU_STR_(x)

/* Arch-prefixed syscall prototypes (unevaluated; used only for static_call types). */
extern long KSU_SYS_PREFIX(close)(const struct pt_regs *);
extern long KSU_SYS_PREFIX(setns)(const struct pt_regs *);
extern long KSU_SYS_PREFIX(unshare)(const struct pt_regs *);

KSU_DEFINE_STATIC_CALL_NULL(ksu_sc_sys_close, KSU_SYS_PREFIX(close));
KSU_DEFINE_STATIC_CALL_NULL(ksu_sc_sys_setns, KSU_SYS_PREFIX(setns));
KSU_DEFINE_STATIC_CALL_NULL(ksu_sc_sys_unshare, KSU_SYS_PREFIX(unshare));

/* Static-call slots for unexported kernel functions. */
KSU_DEFINE_STATIC_CALL_NULL(ksu_sc_find_task_by_vpid, find_task_by_vpid);
KSU_DEFINE_STATIC_CALL_NULL(ksu_sc_copy_to_kernel_nofault, copy_to_kernel_nofault);
KSU_DEFINE_STATIC_CALL_NULL(ksu_sc_ns_get_path, ns_get_path);
KSU_DEFINE_STATIC_CALL_NULL(ksu_sc_set_fs_pwd, set_fs_pwd);
KSU_DEFINE_STATIC_CALL_NULL(ksu_sc_task_work_add, task_work_add);
KSU_DEFINE_STATIC_CALL_NULL(ksu_sc_strncpy_from_user_nofault, strncpy_from_user_nofault);
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 14, 0)
KSU_DEFINE_STATIC_CALL_NULL(ksu_sc_dentry_open_nonotify, dentry_open_nonotify);
#endif
KSU_DEFINE_STATIC_CALL_NULL(ksu_sc_get_mm_exe_file, get_mm_exe_file);
KSU_DEFINE_STATIC_CALL_NULL(ksu_sc_alloc_uid, alloc_uid);
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 14, 0)
KSU_DEFINE_STATIC_CALL_NULL(ksu_sc_set_cred_ucounts, set_cred_ucounts);
#endif
KSU_DEFINE_STATIC_CALL_NULL(ksu_sc_seccomp_filter_release, seccomp_filter_release);
KSU_DEFINE_STATIC_CALL_NULL(ksu_sc_kallsyms_lookup_size_offset, kallsyms_lookup_size_offset);
KSU_DEFINE_STATIC_CALL_NULL(ksu_sc_change_pid, change_pid);
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 15, 0)
KSU_DEFINE_STATIC_CALL_NULL(ksu_sc_free_pids, free_pids);
#endif
KSU_DEFINE_STATIC_CALL_NULL(ksu_sc_path_mount, path_mount);
KSU_DEFINE_STATIC_CALL_NULL(ksu_sc_path_umount, path_umount);
KSU_DEFINE_STATIC_CALL_NULL(ksu_sc_fsnotify_destroy_group, fsnotify_destroy_group);

/* ext4_unregister_sysfs may live in ext4.ko; resolved optionally/lazily. */
KSU_DEFINE_STATIC_CALL_NULL(ksu_sc_ext4_unregister_sysfs, ext4_unregister_sysfs);
static bool ext4_unregister_sysfs_builtin;
static DEFINE_MUTEX(ext4_unregister_sysfs_lock);

/* Resolved data symbols. */
rwlock_t *ksu_tasklist_lock;
struct mm_struct *ksu_init_mm;
const struct proc_ns_operations *ksu_mntns_operations;
struct tracepoint *ksu_tp_sys_enter;
struct tracepoint *ksu_tp_sys_exit;
struct tracepoint *ksu_tp_sched_process_exec;
struct tracepoint *ksu_tp_sched_process_exit;

long __nocfi ksu_sys_close_impl(int fd)
{
    struct pt_regs regs = { 0 };

    if (unlikely(!KSU_STATIC_CALL_QUERY(ksu_sc_sys_close)))
        return -ENOSYS;
    PT_REGS_SYSCALL_PARM1(&regs) = (unsigned long)fd;
    return KSU_STATIC_CALL(ksu_sc_sys_close)(&regs);
}

long __nocfi ksu_sys_setns_impl(int fd, int flags)
{
    struct pt_regs regs = { 0 };

    if (unlikely(!KSU_STATIC_CALL_QUERY(ksu_sc_sys_setns)))
        return -ENOSYS;
    PT_REGS_SYSCALL_PARM1(&regs) = (unsigned long)fd;
    PT_REGS_PARM2(&regs) = (unsigned long)flags;
    return KSU_STATIC_CALL(ksu_sc_sys_setns)(&regs);
}

long __nocfi ksu_sys_unshare_impl(unsigned long flags)
{
    struct pt_regs regs = { 0 };

    if (unlikely(!KSU_STATIC_CALL_QUERY(ksu_sc_sys_unshare)))
        return -ENOSYS;
    PT_REGS_SYSCALL_PARM1(&regs) = flags;
    return KSU_STATIC_CALL(ksu_sc_sys_unshare)(&regs);
}

int __nocfi ksu_ext4_unregister_sysfs_call(struct super_block *sb)
{
    if (ext4_unregister_sysfs_builtin) {
        KSU_STATIC_CALL(ksu_sc_ext4_unregister_sysfs)(sb);
        return 0;
    }

    /*
     * When ext4 is built as a loadable module (CONFIG_EXT4_FS=m), resolve
     * ext4_unregister_sysfs lazily while the caller holds a reference to the
     * mounted ext4 superblock (pinning ext4.ko), then clear the slot so a
     * later ext4 unload/reload cannot leave a stale address.
     */
    mutex_lock(&ext4_unregister_sysfs_lock);
    unsigned long addr = ksu_kallsyms_lookup_any("ext4_unregister_sysfs");
    if (!addr) {
        mutex_unlock(&ext4_unregister_sysfs_lock);
        pr_err("failed to resolve ext4_unregister_sysfs\n");
        return -ENOENT;
    }
    KSU_STATIC_CALL_UPDATE(ksu_sc_ext4_unregister_sysfs, (typeof(&ext4_unregister_sysfs))addr);
    KSU_STATIC_CALL(ksu_sc_ext4_unregister_sysfs)(sb);
    KSU_STATIC_CALL_UPDATE(ksu_sc_ext4_unregister_sysfs, NULL);
    mutex_unlock(&ext4_unregister_sysfs_lock);
    return 0;
}

static int ksu_resolve_data(void **dst, const char *name)
{
    unsigned long addr = find_kernel_symbol_exact(name);

    if (!addr) {
        pr_err("failed to resolve kernel symbol: %s\n", name);
        return -ENOENT;
    }
    *dst = (void *)addr;
    return 0;
}

#define KSU_RESOLVE_SC(slot, sym_name, proto)                                                                          \
    ({                                                                                                                 \
        unsigned long __addr = find_kernel_symbol_exact(sym_name);                                                     \
        int __rc = 0;                                                                                                  \
        if (!__addr) {                                                                                                 \
            pr_err("failed to resolve kernel symbol: %s\n", sym_name);                                                 \
            __rc = -ENOENT;                                                                                            \
        } else {                                                                                                       \
            KSU_STATIC_CALL_UPDATE(slot, (typeof(&proto))__addr);                                                      \
        }                                                                                                              \
        __rc;                                                                                                          \
    })

#define KSU_RESOLVE_FN(name) KSU_RESOLVE_SC(ksu_sc_##name, #name, name)

int __init ksu_init_unexported_symbols(void)
{
    int failed = 0;
    unsigned long ext4_addr;

    if (KSU_RESOLVE_FN(find_task_by_vpid))
        failed++;
    if (KSU_RESOLVE_FN(copy_to_kernel_nofault))
        failed++;
    if (KSU_RESOLVE_FN(ns_get_path))
        failed++;
    if (KSU_RESOLVE_FN(set_fs_pwd))
        failed++;
    if (KSU_RESOLVE_FN(task_work_add))
        failed++;
    if (KSU_RESOLVE_FN(strncpy_from_user_nofault))
        failed++;
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 14, 0)
    if (KSU_RESOLVE_FN(dentry_open_nonotify))
        failed++;
#endif
    if (KSU_RESOLVE_FN(get_mm_exe_file))
        failed++;
    if (KSU_RESOLVE_FN(alloc_uid))
        failed++;
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 14, 0)
    if (KSU_RESOLVE_FN(set_cred_ucounts))
        failed++;
#endif
    if (KSU_RESOLVE_FN(seccomp_filter_release))
        failed++;
    if (KSU_RESOLVE_FN(kallsyms_lookup_size_offset))
        failed++;
    if (KSU_RESOLVE_FN(change_pid))
        failed++;
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 15, 0)
    if (KSU_RESOLVE_FN(free_pids))
        failed++;
#endif
    if (KSU_RESOLVE_FN(path_mount))
        failed++;
    if (KSU_RESOLVE_FN(path_umount))
        failed++;
    if (KSU_RESOLVE_FN(fsnotify_destroy_group))
        failed++;

    /* Optional built-in resolution for ext4_unregister_sysfs; lazy fallback handles ext4.ko. */
    ext4_addr = find_kernel_symbol_exact("ext4_unregister_sysfs");
    if (ext4_addr) {
        KSU_STATIC_CALL_UPDATE(ksu_sc_ext4_unregister_sysfs, (typeof(&ext4_unregister_sysfs))ext4_addr);
        ext4_unregister_sysfs_builtin = true;
    }

    if (ksu_resolve_data((void **)&ksu_tasklist_lock, "tasklist_lock"))
        failed++;
    if (ksu_resolve_data((void **)&ksu_init_mm, "init_mm"))
        failed++;
    if (ksu_resolve_data((void **)&ksu_mntns_operations, "mntns_operations"))
        failed++;

    if (KSU_RESOLVE_SC(ksu_sc_sys_close, KSU_STR(KSU_SYS_PREFIX(close)), KSU_SYS_PREFIX(close)))
        failed++;
    if (KSU_RESOLVE_SC(ksu_sc_sys_setns, KSU_STR(KSU_SYS_PREFIX(setns)), KSU_SYS_PREFIX(setns)))
        failed++;
    if (KSU_RESOLVE_SC(ksu_sc_sys_unshare, KSU_STR(KSU_SYS_PREFIX(unshare)), KSU_SYS_PREFIX(unshare)))
        failed++;

#if defined(CONFIG_HAVE_SYSCALL_TRACEPOINTS) && defined(CONFIG_TRACEPOINTS)
    if (ksu_resolve_data((void **)&ksu_tp_sys_enter, "__tracepoint_sys_enter"))
        failed++;
    if (ksu_resolve_data((void **)&ksu_tp_sys_exit, "__tracepoint_sys_exit"))
        failed++;
#endif
#ifdef CONFIG_KSU_NON_ANDROID
    if (ksu_resolve_data((void **)&ksu_tp_sched_process_exec, "__tracepoint_sched_process_exec"))
        failed++;
    if (ksu_resolve_data((void **)&ksu_tp_sched_process_exit, "__tracepoint_sched_process_exit"))
        failed++;
#endif

    if (failed) {
        pr_err("failed to resolve %d required kernel symbol(s)\n", failed);
        return -ENOENT;
    }

    return 0;
}
