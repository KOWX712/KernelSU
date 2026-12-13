#include "linux/printk.h"
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/kprobes.h>
#include <linux/tracepoint.h>
#include <asm/syscall.h>
#include <linux/module.h>
#include <linux/ptrace.h>
#include <linux/slab.h>
#include <linux/task_work.h>
#include <linux/workqueue.h>
#include <trace/events/sched.h>
#include <trace/events/syscalls.h>

#include <linux/version.h>
#include <linux/binfmts.h>
#include <linux/dcache.h>
#include <linux/sched/signal.h>
#include <linux/sched/task_stack.h>
#include <linux/compat.h>

#include "arch.h"
#include "core/unload.h"
#include "klog.h" // IWYU pragma: keep
#include "hook/syscall_hook_manager.h"
#include "hook/tp_marker.h"
#include "feature/sucompat.h"
#include "hook/setuid_hook.h"
#include "hook/syscall_hook.h"
#include "hook/syscall_event_bridge.h"
#include "infra/android_ns.h"
#include "infra/seccomp_cache.h"
#include "infra/unexported.h"
#include "manager/manager_observer.h"
#include "policy/app_profile.h"
#include "runtime/ksud.h"
#include "supercall/supercall.h"
#if defined(__riscv)
#include "hook/riscv64/syscall_regs.h"
#endif

#ifdef CONFIG_KRETPROBES

static struct kretprobe *init_kretprobe(const char *name, kretprobe_handler_t handler)
{
    struct kretprobe *rp = kzalloc(sizeof(struct kretprobe), GFP_KERNEL);
    if (!rp)
        return NULL;
    rp->kp.symbol_name = name;
    rp->handler = handler;
    rp->data_size = 0;
    rp->maxactive = 0;

    int ret = register_kretprobe(rp);
    pr_info("hook_manager: register_%s kretprobe: %d\n", name, ret);
    if (ret) {
        kfree(rp);
        return NULL;
    }

    return rp;
}

static void destroy_kretprobe(struct kretprobe **rp_ptr)
{
    struct kretprobe *rp = *rp_ptr;
    if (!rp)
        return;
    unregister_kretprobe(rp);
    synchronize_rcu();
    kfree(rp);
    *rp_ptr = NULL;
}

static int syscall_regfunc_handler(struct kretprobe_instance *ri, struct pt_regs *regs)
{
    unsigned long flags;
    ksu_tp_marker_lock(&flags);
    if (ksu_tp_marker_reg_count() < 1) {
        // while install our tracepoint, mark our processes
        ksu_mark_running_process_locked();
    } else if (ksu_tp_marker_reg_count() == 1) {
        // while other tracepoint first added, mark all processes
        ksu_mark_all_process();
    }
    ksu_tp_marker_inc_reg_count();
    ksu_tp_marker_unlock(&flags);
    return 0;
}

static int syscall_unregfunc_handler(struct kretprobe_instance *ri, struct pt_regs *regs)
{
    unsigned long flags;
    ksu_tp_marker_lock(&flags);
    ksu_tp_marker_dec_reg_count();
    if (ksu_tp_marker_reg_count() <= 0) {
        // while no tracepoint left, unmark all processes
        ksu_unmark_all_process();
    } else if (ksu_tp_marker_reg_count() == 1) {
        // while just our tracepoint left, unmark disallowed processes
        ksu_mark_running_process_locked();
    }
    ksu_tp_marker_unlock(&flags);
    return 0;
}

static struct kretprobe *syscall_regfunc_rp = NULL;
static struct kretprobe *syscall_unregfunc_rp = NULL;
#endif

#ifdef CONFIG_HAVE_SYSCALL_TRACEPOINTS
// sys_enter handler: redirect hooked syscalls to the dispatcher
static void ksu_sys_enter_handler(void *data, struct pt_regs *regs, long id)
{
    if (!ksu_is_current_android_ns())
        return;

#if defined(__x86_64__)
    if (unlikely(in_compat_syscall()))
#elif defined(__aarch64__) || defined(__riscv)
    if (unlikely(is_compat_task()))
#endif
        return;

    if (ksu_dispatcher_nr < 0)
        return;

    if (ksu_has_syscall_hook(id)) {
        struct pt_regs *current_regs = task_pt_regs(current);

#if defined(__x86_64__)
        // Stash the original syscall number in ax.
        // We use ax because it currently just holds -ENOSYS and is safe to overwrite.
        current_regs->ax = id;
        current_regs->orig_ax = ksu_dispatcher_nr;
#elif defined(__aarch64__)
        PT_REGS_ORIG_SYSCALL(current_regs) = id;
        current_regs->syscallno = ksu_dispatcher_nr;
#elif defined(__riscv)
        /* orig_a0 retains argument zero; a0 is the -ENOSYS return slot. */
        ksu_riscv_redirect_syscall(current_regs, id, ksu_dispatcher_nr);
#endif
    }
}
#endif

#ifdef CONFIG_KSU_NON_ANDROID
static DEFINE_MUTEX(ksu_android_cleanup_mutex);
static u64 ksu_android_cleaned_gen;

struct ksu_init_prepare_tw {
    struct callback_head cb;
    u64 cleanup_gen;
};

static void ksu_android_run_pending_cleanup(u64 target_gen)
{
    if (!target_gen)
        return;

    mutex_lock(&ksu_android_cleanup_mutex);
    if (ksu_android_cleaned_gen < target_gen) {
        ksu_observer_reset();
        ksu_reset_ksud_status();
        ksu_supercalls_reset();
        ksu_start_ksud_execve_hook();
        WRITE_ONCE(ksu_android_cleaned_gen, target_gen);
        pr_info("hook_manager: Android lifecycle state reset (gen=%llu)\n", target_gen);
    }
    mutex_unlock(&ksu_android_cleanup_mutex);
}

static void ksu_init_prepare_tw_func(struct callback_head *cb)
{
    struct ksu_init_prepare_tw *tw = container_of(cb, struct ksu_init_prepare_tw, cb);
    u64 cleanup_gen = tw->cleanup_gen;

    kfree(tw);
    if (!ksu_is_unloading() && !(current->flags & PF_EXITING)) {
        ksu_android_run_pending_cleanup(cleanup_gen);
        if (current->seccomp.mode != 0)
            ksu_disable_seccomp();
    }
    module_put(THIS_MODULE);
}

static void ksu_android_exit_reset_fn(struct work_struct *work)
{
    ksu_android_ns_drain_retired();
    ksu_android_run_pending_cleanup(ksu_android_ns_cleanup_gen());
}

static DECLARE_WORK(ksu_android_exit_reset_work, ksu_android_exit_reset_fn);

static bool is_android_init_exec(struct task_struct *p, struct linux_binprm *bprm)
{
    struct pid_namespace *ns;
    char buf[64];
    char *path;

    if (!bprm || !bprm->filename)
        return false;

    if (!ksu_is_ns_init(p))
        return false;

    ns = task_active_pid_ns(p);
    if (!ns || ns->level == 0)
        return false;

    if (strcmp(bprm->filename, "/system/bin/init") == 0)
        return true;

    /*
     * Waydroid's LXC config executes /init, which on Android 10+ is a symlink
     * to /system/bin/init. Check the resolved d_path so we catch the initial
     * exec without matching unrelated Linux containers (e.g. Docker s6 /init).
     */
    if (strcmp(bprm->filename, "/init") == 0 && bprm->file) {
        path = d_path(&bprm->file->f_path, buf, sizeof(buf));
        if (!IS_ERR(path) && strcmp(path, "/system/bin/init") == 0)
            return true;
    }

    return false;
}

static void ksu_process_exec_handler(void *data, struct task_struct *p, pid_t old_pid, struct linux_binprm *bprm)
{
    struct pid_namespace *ns;
    u64 cleanup_gen;
    bool need_cleanup;
    int reg;

    if (!is_android_init_exec(p, bprm))
        return;

    ns = task_active_pid_ns(p);
    reg = ksu_android_ns_register(ns);
    if (reg < 0)
        return;

    if (reg > 0)
        pr_info("hook_manager: Android init namespace started (pid=%d, level=%u)\n", p->pid, ns->level);

    ksu_set_task_tracepoint_flag(p);

    /*
     * Waydroid's LXC container installs a seccomp filter that kills tasks
     * calling __NR_reboot (used by KernelSU's supercall bootstrap). Allow
     * __NR_reboot in the cache immediately, and schedule a TWA_RESUME task_work
     * to run any pending lifecycle cleanup from a previous container and detach
     * the inherited seccomp filter before Android init enters userspace.
     */
    if (p->seccomp.mode != 0 && p->sighand && p->seccomp.filter) {
        unsigned long flags;

        spin_lock_irqsave(&p->sighand->siglock, flags);
        ksu_seccomp_allow_cache(p->seccomp.filter, __NR_reboot);
        spin_unlock_irqrestore(&p->sighand->siglock, flags);
    }

    cleanup_gen = ksu_android_ns_cleanup_gen();
    need_cleanup = (reg > 0 && cleanup_gen > READ_ONCE(ksu_android_cleaned_gen));

    if ((p->seccomp.mode != 0 || need_cleanup) && !ksu_is_unloading() && try_module_get(THIS_MODULE)) {
        struct ksu_init_prepare_tw *tw = kzalloc(sizeof(*tw), GFP_ATOMIC);
        if (tw) {
            tw->cb.func = ksu_init_prepare_tw_func;
            tw->cleanup_gen = need_cleanup ? cleanup_gen : 0;
            if (ksu_task_work_add(p, &tw->cb, TWA_RESUME)) {
                kfree(tw);
                module_put(THIS_MODULE);
                pr_warn("hook_manager: failed to schedule init prepare task_work\n");
            }
        } else {
            module_put(THIS_MODULE);
        }
    }

    if (ksu_android_ns_has_retired())
        schedule_work(&ksu_android_exit_reset_work);
}

#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 16, 0)
static void ksu_process_exit_handler(void *data, struct task_struct *p)
#else
static void ksu_process_exit_handler(void *data, struct task_struct *p, bool group_dead)
#endif
{
    struct pid_namespace *ns;
    bool last_active = false;

    if (!ksu_is_ns_init(p))
        return;

    ns = task_active_pid_ns(p);
    if (!ns || ns->level == 0)
        return;

    if (ksu_android_ns_unregister(ns, &last_active)) {
        pr_info("hook_manager: Android init namespace exiting (pid=%d, level=%u, last=%d)\n", p->pid, ns->level,
                last_active);
        if (last_active) {
            ksu_reset_ksud_status_atomic();
            ksu_supercalls_reset_flags();
        }
        schedule_work(&ksu_android_exit_reset_work);
    }
}
#endif

void __init ksu_syscall_hook_manager_init(void)
{
    int ret;
    pr_info("hook_manager: ksu_hook_manager_init called\n");

#ifdef CONFIG_KRETPROBES
    syscall_regfunc_rp = init_kretprobe("syscall_regfunc", syscall_regfunc_handler);
    syscall_unregfunc_rp = init_kretprobe("syscall_unregfunc", syscall_unregfunc_handler);
#endif

    // Register syscall hooks via dispatcher
    ksu_register_syscall_hook(__NR_setresuid, ksu_hook_setresuid);
    ksu_register_syscall_hook(__NR_execve, ksu_hook_execve);
    ksu_register_syscall_hook(__NR_execveat, ksu_hook_execveat);
    ksu_register_syscall_hook(__NR_newfstatat, ksu_hook_newfstatat);
    ksu_register_syscall_hook(__NR_faccessat, ksu_hook_faccessat);

#ifdef CONFIG_HAVE_SYSCALL_TRACEPOINTS
    if (!ksu_tp_sys_enter) {
        pr_err("hook_manager: sys_enter tracepoint unresolved\n");
        ret = -ENOENT;
    } else {
        ret = tracepoint_probe_register_prio(ksu_tp_sys_enter, (void *)ksu_sys_enter_handler, NULL, INT_MIN);
    }
#ifndef CONFIG_KRETPROBES
    ksu_mark_running_process_locked();
#endif
    if (ret) {
        pr_err("hook_manager: failed to register sys_enter tracepoint: %d\n", ret);
    } else {
        pr_info("hook_manager: sys_enter tracepoint registered\n");
    }
#endif

#ifdef CONFIG_KSU_NON_ANDROID
    if (!ksu_tp_sched_process_exec) {
        pr_err("hook_manager: sched_process_exec tracepoint unresolved\n");
        ret = -ENOENT;
    } else {
        ret = tracepoint_probe_register(ksu_tp_sched_process_exec, (void *)ksu_process_exec_handler, NULL);
    }
    if (ret) {
        pr_err("hook_manager: failed to register sched_process_exec tracepoint: %d\n", ret);
    } else {
        pr_info("hook_manager: sched_process_exec tracepoint registered\n");
    }

    if (!ksu_tp_sched_process_exit) {
        pr_err("hook_manager: sched_process_exit tracepoint unresolved\n");
        ret = -ENOENT;
    } else {
        ret = tracepoint_probe_register(ksu_tp_sched_process_exit, (void *)ksu_process_exit_handler, NULL);
    }
    if (ret) {
        pr_err("hook_manager: failed to register sched_process_exit tracepoint: %d\n", ret);
    } else {
        pr_info("hook_manager: sched_process_exit tracepoint registered\n");
    }
#endif

    ksu_setuid_hook_init();
    ksu_sucompat_init();
}

void __exit ksu_syscall_hook_manager_exit(void)
{
    pr_info("hook_manager: ksu_hook_manager_exit called\n");
#ifdef CONFIG_HAVE_SYSCALL_TRACEPOINTS
    if (ksu_tp_sys_enter)
        tracepoint_probe_unregister(ksu_tp_sys_enter, (void *)ksu_sys_enter_handler, NULL);
    tracepoint_synchronize_unregister();
    pr_info("hook_manager: sys_enter tracepoint unregistered\n");
#endif

#ifdef CONFIG_KSU_NON_ANDROID
    if (ksu_tp_sched_process_exec)
        tracepoint_probe_unregister(ksu_tp_sched_process_exec, (void *)ksu_process_exec_handler, NULL);
    if (ksu_tp_sched_process_exit)
        tracepoint_probe_unregister(ksu_tp_sched_process_exit, (void *)ksu_process_exit_handler, NULL);
    tracepoint_synchronize_unregister();
    cancel_work_sync(&ksu_android_exit_reset_work);
    pr_info("hook_manager: sched_process tracepoints unregistered\n");
#endif

#ifdef CONFIG_KRETPROBES
    destroy_kretprobe(&syscall_regfunc_rp);
    destroy_kretprobe(&syscall_unregfunc_rp);
#endif

    ksu_unregister_syscall_hook(__NR_setresuid);
    ksu_unregister_syscall_hook(__NR_execve);
    ksu_unregister_syscall_hook(__NR_execveat);
    ksu_unregister_syscall_hook(__NR_newfstatat);
    ksu_unregister_syscall_hook(__NR_faccessat);

    ksu_syscall_hook_exit();

    ksu_sucompat_exit();
    ksu_setuid_hook_exit();
}
