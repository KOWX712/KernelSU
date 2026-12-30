#ifdef CONFIG_KSU_NON_ANDROID

#include <linux/atomic.h>
#include <linux/list.h>
#include <linux/pid_namespace.h>
#include <linux/rcupdate.h>
#include <linux/slab.h>
#include <linux/spinlock.h>

#include "klog.h" // IWYU pragma: keep
#include "infra/android_ns.h"

#define KSU_ANDROID_NS_MAX 8

struct ksu_retired_ns {
    struct list_head list;
    struct pid_namespace *ns;
};

static DEFINE_SPINLOCK(android_ns_lock);
static struct pid_namespace *android_ns_slots[KSU_ANDROID_NS_MAX];
static atomic_t android_ns_active = ATOMIC_INIT(0);
static u64 android_ns_cleanup_gen;

static LIST_HEAD(retired_ns_list);

static bool ksu_pid_ns_is_dead(const struct pid_namespace *ns)
{
    if (!ns)
        return true;
    /*
     * zap_pid_ns_processes() clears PIDNS_ADDING when the container's child
     * reaper exits. Treat namespaces without PIDNS_ADDING or child_reaper as
     * dead so subsequent container starts can reuse slots cleanly.
     */
    return !(READ_ONCE(ns->pid_allocated) & PIDNS_ADDING) || !READ_ONCE(ns->child_reaper);
}

static void ksu_queue_retired_ns_locked(struct pid_namespace *ns)
{
    struct ksu_retired_ns *node;

    if (!ns)
        return;

    node = kmalloc(sizeof(*node), GFP_ATOMIC);
    if (!node) {
        pr_warn("android_ns: failed to allocate retired ns node, leaking pid_ns ref\n");
        return;
    }
    node->ns = ns;
    list_add_tail(&node->list, &retired_ns_list);
}

static void ksu_prune_dead_ns_locked(void)
{
    int i;
    bool pruned = false;

    for (i = 0; i < KSU_ANDROID_NS_MAX; i++) {
        struct pid_namespace *entry = android_ns_slots[i];

        if (!entry)
            continue;
        if (ksu_pid_ns_is_dead(entry)) {
            WRITE_ONCE(android_ns_slots[i], NULL);
            atomic_dec(&android_ns_active);
            ksu_queue_retired_ns_locked(entry);
            pruned = true;
        }
    }

    if (pruned && atomic_read(&android_ns_active) == 0)
        WRITE_ONCE(android_ns_cleanup_gen, android_ns_cleanup_gen + 1);
}

/*
 * Register an Android container PID namespace.
 * Returns:
 *   1 if newly registered,
 *   0 if already registered,
 *  <0 on error (e.g. invalid namespace or table full).
 */
int ksu_android_ns_register(struct pid_namespace *ns)
{
    unsigned long flags;
    int i, empty_idx = -1;

    if (!ns || ns->level == 0)
        return -EINVAL;

    spin_lock_irqsave(&android_ns_lock, flags);

    for (i = 0; i < KSU_ANDROID_NS_MAX; i++) {
        if (android_ns_slots[i] == ns) {
            spin_unlock_irqrestore(&android_ns_lock, flags);
            return 0;
        }
    }

    ksu_prune_dead_ns_locked();

    for (i = 0; i < KSU_ANDROID_NS_MAX; i++) {
        if (!android_ns_slots[i]) {
            empty_idx = i;
            break;
        }
    }

    if (empty_idx < 0) {
        spin_unlock_irqrestore(&android_ns_lock, flags);
        pr_err("android_ns: active namespace table full (max=%d)\n", KSU_ANDROID_NS_MAX);
        return -ENOSPC;
    }

    get_pid_ns(ns);
    WRITE_ONCE(android_ns_slots[empty_idx], ns);
    /* Release barrier pairs with atomic_read_acquire() in ksu_is_pid_ns_android(). */
    atomic_inc_return_release(&android_ns_active);

    spin_unlock_irqrestore(&android_ns_lock, flags);
    return 1;
}

/*
 * Unregister an exiting Android container PID namespace.
 * Safe to call from atomic tracepoint context (defers put_pid_ns to
 * ksu_android_ns_drain_retired() in sleepable context).
 */
bool ksu_android_ns_unregister(struct pid_namespace *ns, bool *last_active)
{
    unsigned long flags;
    bool removed = false;
    bool is_last = false;
    int i;

    if (last_active)
        *last_active = false;

    if (!ns || ns->level == 0)
        return false;

    spin_lock_irqsave(&android_ns_lock, flags);

    for (i = 0; i < KSU_ANDROID_NS_MAX; i++) {
        if (android_ns_slots[i] == ns) {
            WRITE_ONCE(android_ns_slots[i], NULL);
            atomic_dec(&android_ns_active);
            ksu_queue_retired_ns_locked(ns);
            removed = true;
            break;
        }
    }

    ksu_prune_dead_ns_locked();

    is_last = (atomic_read(&android_ns_active) == 0);
    if (removed && is_last)
        WRITE_ONCE(android_ns_cleanup_gen, android_ns_cleanup_gen + 1);

    if (last_active)
        *last_active = is_last;

    spin_unlock_irqrestore(&android_ns_lock, flags);
    return removed;
}

static bool ksu_is_pid_ns_android(struct pid_namespace *ns)
{
    struct pid_namespace *cur;
    int i;

    /* Fast path: host processes live in init_pid_ns (level 0). */
    if (likely(!ns || ns->level == 0))
        return false;

    if (!atomic_read_acquire(&android_ns_active))
        return false;

    for (cur = ns; cur && cur->level > 0; cur = cur->parent) {
        for (i = 0; i < KSU_ANDROID_NS_MAX; i++) {
            if (READ_ONCE(android_ns_slots[i]) == cur)
                return true;
        }
    }

    return false;
}

bool ksu_is_current_android_ns(void)
{
    return ksu_is_pid_ns_android(task_active_pid_ns(current));
}

bool ksu_is_task_android_ns(struct task_struct *t)
{
    struct pid_namespace *ns;
    bool match;

    if (!t)
        return false;

    rcu_read_lock();
    ns = task_active_pid_ns(t);
    match = ksu_is_pid_ns_android(ns);
    rcu_read_unlock();
    return match;
}

bool ksu_android_ns_has_active(void)
{
    return atomic_read(&android_ns_active) > 0;
}

bool ksu_android_ns_has_retired(void)
{
    unsigned long flags;
    bool has;

    spin_lock_irqsave(&android_ns_lock, flags);
    has = !list_empty(&retired_ns_list);
    spin_unlock_irqrestore(&android_ns_lock, flags);
    return has;
}

u64 ksu_android_ns_cleanup_gen(void)
{
    unsigned long flags;
    u64 gen;

    spin_lock_irqsave(&android_ns_lock, flags);
    gen = android_ns_cleanup_gen;
    spin_unlock_irqrestore(&android_ns_lock, flags);
    return gen;
}

/*
 * Release retired pid_namespace references after an RCU grace period so
 * concurrent lockless readers can never observe a freed pid_namespace.
 * Must be called from sleepable context.
 */
void ksu_android_ns_drain_retired(void)
{
    LIST_HEAD(local);
    struct ksu_retired_ns *node, *tmp;
    unsigned long flags;

    spin_lock_irqsave(&android_ns_lock, flags);
    list_splice_init(&retired_ns_list, &local);
    spin_unlock_irqrestore(&android_ns_lock, flags);

    if (list_empty(&local))
        return;

    synchronize_rcu();
    list_for_each_entry_safe (node, tmp, &local, list) {
        list_del(&node->list);
        put_pid_ns(node->ns);
        kfree(node);
    }
}

void ksu_android_ns_exit(void)
{
    unsigned long flags;
    int i;

    spin_lock_irqsave(&android_ns_lock, flags);
    for (i = 0; i < KSU_ANDROID_NS_MAX; i++) {
        if (android_ns_slots[i]) {
            ksu_queue_retired_ns_locked(android_ns_slots[i]);
            WRITE_ONCE(android_ns_slots[i], NULL);
        }
    }
    atomic_set(&android_ns_active, 0);
    spin_unlock_irqrestore(&android_ns_lock, flags);

    ksu_android_ns_drain_retired();
}

#endif /* CONFIG_KSU_NON_ANDROID */
