#include <linux/atomic.h>
#include <linux/errno.h>
#include <linux/rcupdate.h>
#include <linux/srcu.h>

#include "core/unload.h"
#include "klog.h" // IWYU pragma: keep

static struct srcu_struct ksu_unload_srcu;
static atomic_t ksu_unloading = ATOMIC_INIT(0);
static bool ksu_unload_initialized;

int __init ksu_unload_init(void)
{
    int ret = init_srcu_struct(&ksu_unload_srcu);
    if (ret) {
        pr_err("unload: init_srcu_struct failed: %d\n", ret);
        return ret;
    }
    atomic_set(&ksu_unloading, 0);
    ksu_unload_initialized = true;
    return 0;
}

void ksu_unload_begin(void)
{
    atomic_set(&ksu_unloading, 1);
}

bool ksu_is_unloading(void)
{
    return unlikely(atomic_read(&ksu_unloading) != 0);
}

int ksu_unload_enter(void)
{
    if (unlikely(!ksu_unload_initialized))
        return -ESHUTDOWN;

    return srcu_read_lock(&ksu_unload_srcu);
}

void ksu_unload_exit_section(int idx)
{
    if (likely(idx >= 0))
        srcu_read_unlock(&ksu_unload_srcu, idx);
}

void ksu_unload_drain(void)
{
    /*
     * First synchronize_rcu_tasks() ensures any task preempted after entering
     * a trampoline or hook prologue (before srcu_read_lock()) reaches a
     * voluntary quiescent state and therefore either exits or enters SRCU.
     */
    synchronize_rcu_tasks();
    if (ksu_unload_initialized)
        synchronize_srcu(&ksu_unload_srcu);
    synchronize_rcu();
    /*
     * Second synchronize_rcu_tasks() ensures any task preempted after
     * srcu_read_unlock() finishes returning out of kernelsu.ko text.
     */
    synchronize_rcu_tasks();
}

void ksu_unload_exit(void)
{
    if (!ksu_unload_initialized)
        return;
    ksu_unload_initialized = false;
    cleanup_srcu_struct(&ksu_unload_srcu);
}
