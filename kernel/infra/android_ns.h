#ifndef __KSU_INFRA_ANDROID_NS_H
#define __KSU_INFRA_ANDROID_NS_H

#include <linux/pid.h>
#include <linux/pid_namespace.h>
#include <linux/sched.h>
#include <linux/types.h>

/*
 * Check whether @t is PID 1 (child reaper) of its own PID namespace.
 * Unlike task_pid_vnr(t) == 1, this inspects @t's own namespace even when
 * called from a task in a different namespace (e.g. host context).
 */
static inline bool ksu_is_ns_init(struct task_struct *t)
{
    struct pid *pid;

    if (!t)
        return false;
    pid = task_pid(t);
    return pid && is_child_reaper(pid);
}

#ifdef CONFIG_KSU_NON_ANDROID

int ksu_android_ns_register(struct pid_namespace *ns);
bool ksu_android_ns_unregister(struct pid_namespace *ns, bool *last_active);
bool ksu_is_task_android_ns(struct task_struct *t);
bool ksu_is_current_android_ns(void);
bool ksu_android_ns_has_active(void);
bool ksu_android_ns_has_retired(void);
u64 ksu_android_ns_cleanup_gen(void);
void ksu_android_ns_drain_retired(void);
void ksu_android_ns_exit(void);

#else /* !CONFIG_KSU_NON_ANDROID */

static inline int ksu_android_ns_register(struct pid_namespace *ns)
{
    return 0;
}

static inline bool ksu_android_ns_unregister(struct pid_namespace *ns, bool *last_active)
{
    if (last_active)
        *last_active = false;
    return false;
}

static inline bool ksu_is_task_android_ns(struct task_struct *t)
{
    return true;
}

static inline bool ksu_is_current_android_ns(void)
{
    return true;
}

static inline bool ksu_android_ns_has_active(void)
{
    return true;
}

static inline bool ksu_android_ns_has_retired(void)
{
    return false;
}

static inline u64 ksu_android_ns_cleanup_gen(void)
{
    return 0;
}

static inline void ksu_android_ns_drain_retired(void)
{
}

static inline void ksu_android_ns_exit(void)
{
}

#endif /* CONFIG_KSU_NON_ANDROID */

#endif /* __KSU_INFRA_ANDROID_NS_H */
