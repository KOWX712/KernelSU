#include <linux/cred.h>
#include <linux/dcache.h>
#include <linux/err.h>
#include <linux/file.h>
#include <linux/limits.h>
#include <linux/mm.h>
#include <linux/rcupdate.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/version.h>

#include "selinux/selinux.h"
#include "infra/android_ns.h"
#include "infra/unexported.h"
#include "klog.h" // IWYU pragma: keep
#include "ksu.h"
#include "util.h"

#ifdef KSU_HAS_SELINUX
#include "objsec.h"
#endif

#define KSU_SHELL_UID 2000
#define KSU_WEBVIEW_ZYGOTE_UID 1053

/*
 * Lockless, atomic-safe copy of t->comm. Safe to call under tasklist_lock or
 * rcu_read_lock() without taking task_lock().
 */
static void ksu_read_task_comm(struct task_struct *t, char comm[TASK_COMM_LEN])
{
    memcpy(comm, t->comm, TASK_COMM_LEN);
    comm[TASK_COMM_LEN - 1] = '\0';
}

static bool ksu_comm_is_zygote(struct task_struct *t, const struct cred *cred)
{
    char comm[TASK_COMM_LEN];

    ksu_read_task_comm(t, comm);
    if (strncmp(comm, "zygote", 6) == 0 || strncmp(comm, "usap", 4) == 0 ||
        strcmp(comm, "webview_zygote") == 0 || strncmp(comm, "app_process", 11) == 0)
        return true;

    /* Android ZygoteInit temporarily runs with comm "main" before specializing. */
    if (strcmp(comm, "main") == 0 && cred && (cred->uid.val == 0 || cred->uid.val == KSU_WEBVIEW_ZYGOTE_UID))
        return true;

    return false;
}

/*
 * Sleepable executable-path matcher for current. Must only be called from
 * sleepable task context (e.g. syscall hooks), never under spinlocks or RCU.
 */
static bool ksu_current_exe_matches(const char *expected, bool prefix)
{
    struct mm_struct *mm = current->mm;
    struct file *exe_file;
    char *buf, *pathname;
    bool match = false;

    if (!mm)
        return false;

    exe_file = ksu_get_mm_exe_file(mm);
    if (!exe_file)
        return false;

    buf = kmalloc(PATH_MAX, GFP_KERNEL);
    if (buf) {
        pathname = d_path(&exe_file->f_path, buf, PATH_MAX);
        if (!IS_ERR(pathname)) {
            if (prefix)
                match = strncmp(pathname, expected, strlen(expected)) == 0;
            else
                match = strcmp(pathname, expected) == 0;
        }
        kfree(buf);
    }

    fput(exe_file);
    return match;
}

static bool fallback_is_task_ksu_domain(struct task_struct *t, const struct cred *cred)
{
    if (!t || !cred)
        return false;
    if (!ksu_is_task_android_ns(t))
        return false;
    if (cred->uid.val != 0)
        return false;
    /* Zygote runs as UID 0, but must never be treated as a KSU root domain task. */
    if (t->mm && ksu_comm_is_zygote(t, cred))
        return false;
    return true;
}

static bool fallback_is_task_zygote(struct task_struct *t, const struct cred *cred)
{
    if (!t || !t->mm || !ksu_is_task_android_ns(t))
        return false;
    return ksu_comm_is_zygote(t, cred);
}

static bool fallback_is_current_zygote(const struct cred *cred)
{
    if (!current->mm || !ksu_is_current_android_ns())
        return false;
    if (ksu_comm_is_zygote(current, cred))
        return true;
    return ksu_current_exe_matches("/system/bin/app_process", true);
}

static bool fallback_is_current_init(void)
{
    bool parent_is_init;

    if (!ksu_is_current_android_ns())
        return false;
    if (ksu_is_ns_init(current))
        return true;

    rcu_read_lock();
    parent_is_init = ksu_is_ns_init(rcu_dereference(current->real_parent));
    rcu_read_unlock();

    if (!parent_is_init)
        return false;

    return ksu_current_exe_matches("/system/bin/init", false) || ksu_current_exe_matches("/init", false);
}

static bool fallback_is_task_adbd(struct task_struct *t, const struct cred *cred)
{
    char comm[TASK_COMM_LEN];

    if (!t || !cred || !t->mm || !ksu_is_task_android_ns(t))
        return false;
    if (cred->uid.val != 0 && cred->uid.val != KSU_SHELL_UID)
        return false;
    ksu_read_task_comm(t, comm);
    return strcmp(comm, "adbd") == 0;
}

#ifdef KSU_HAS_SELINUX

/*
 * Cached SID values for frequently checked contexts.
 * These are resolved once at init and used for fast u32 comparison
 * instead of expensive string operations on every check.
 */
static u32 cached_su_sid __read_mostly = 0;
static u32 cached_zygote_sid __read_mostly = 0;
static u32 cached_init_sid __read_mostly = 0;
static u32 cached_adbd_sid __read_mostly = 0;
u32 ksu_file_sid __read_mostly = 0;

bool ksu_selinux_initialized(void)
{
    return rcu_access_pointer(selinux_state.policy) != NULL;
}

bool ksu_selinux_use_android_policy(void)
{
    if (!ksu_selinux_initialized())
        return false;
#ifdef CONFIG_KSU_NON_ANDROID
    /*
     * On desktop distros with SELinux enabled (e.g. Fedora targeted policy),
     * selinux_state.policy is non-NULL but Android contexts (u:r:init:s0) do
     * not exist. Only use SELinux SID checks if an Android policy was cached.
     */
    if (!cached_init_sid)
        return false;
#endif
    return true;
}

static int transive_to_domain(const char *domain, struct cred *cred, bool clear_exec_sid)
{
    u32 sid;
    int error;
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 18, 0)
    struct task_security_struct *tsec;
#else
    struct cred_security_struct *tsec;
#endif
    if (!ksu_selinux_initialized())
        return 0;

    tsec = selinux_cred(cred);
    if (!tsec) {
        pr_err("tsec == NULL!\n");
        return -1;
    }
    error = security_secctx_to_secid(domain, strlen(domain), &sid);
    if (error) {
        pr_info("security_secctx_to_secid %s -> sid: %d, error: %d\n", domain, sid, error);
    }
    if (!error) {
        tsec->sid = sid;
        tsec->create_sid = 0;
        tsec->keycreate_sid = 0;
        tsec->sockcreate_sid = 0;
        if (clear_exec_sid) {
            tsec->exec_sid = 0;
        }
    }
    return error;
}

void setup_selinux(const char *domain, struct cred *cred)
{
    if (!ksu_selinux_use_android_policy())
        return;

    if (transive_to_domain(domain, cred, false)) {
        pr_err("transive domain failed.\n");
        return;
    }
}

void setup_ksu_cred(void)
{
    if (!ksu_selinux_use_android_policy())
        return;

    if (transive_to_domain(KERNEL_SU_CONTEXT, ksu_cred, false)) {
        pr_err("setup ksu cred failed.\n");
    }
}

void setenforce(bool enforce)
{
    if (!ksu_selinux_initialized())
        return;
#ifdef CONFIG_SECURITY_SELINUX_DEVELOP
    selinux_state.enforcing = enforce;
#endif
}

bool getenforce(void)
{
    if (!ksu_selinux_initialized())
        return false;
#ifdef CONFIG_SECURITY_SELINUX_DISABLE
    if (selinux_state.disabled) {
        return false;
    }
#endif

#ifdef CONFIG_SECURITY_SELINUX_DEVELOP
    return selinux_state.enforcing;
#else
    return true;
#endif
}

#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 14, 0)
struct lsm_context {
    char *context;
    u32 len;
};

static int __security_secid_to_secctx(u32 secid, struct lsm_context *cp)
{
    return security_secid_to_secctx(secid, &cp->context, &cp->len);
}
static void __security_release_secctx(struct lsm_context *cp)
{
    security_release_secctx(cp->context, cp->len);
}
#else
#define __security_secid_to_secctx security_secid_to_secctx
#define __security_release_secctx security_release_secctx
#endif

void cache_sid(void)
{
    int err;

    if (!ksu_selinux_initialized())
        return;

    err = security_secctx_to_secid(KERNEL_SU_CONTEXT, strlen(KERNEL_SU_CONTEXT), &cached_su_sid);
    if (err) {
        pr_warn("Failed to cache kernel su domain SID: %d\n", err);
        cached_su_sid = 0;
    } else {
        pr_info("Cached su SID: %u\n", cached_su_sid);
    }

    err = security_secctx_to_secid(ZYGOTE_CONTEXT, strlen(ZYGOTE_CONTEXT), &cached_zygote_sid);
    if (err) {
        pr_warn("Failed to cache zygote SID: %d\n", err);
        cached_zygote_sid = 0;
    } else {
        pr_info("Cached zygote SID: %u\n", cached_zygote_sid);
    }

    err = security_secctx_to_secid(INIT_CONTEXT, strlen(INIT_CONTEXT), &cached_init_sid);
    if (err) {
        pr_warn("Failed to cache init SID: %d\n", err);
        cached_init_sid = 0;
    } else {
        pr_info("Cached init SID: %u\n", cached_init_sid);
    }

    err = security_secctx_to_secid(ADBD_CONTEXT, strlen(ADBD_CONTEXT), &cached_adbd_sid);
    if (err) {
        pr_warn("Failed to cache adbd SID: %d\n", err);
        cached_adbd_sid = 0;
    } else {
        pr_info("Cached adbd SID: %u\n", cached_adbd_sid);
    }

    err = security_secctx_to_secid(KSU_FILE_CONTEXT, strlen(KSU_FILE_CONTEXT), &ksu_file_sid);
    if (err) {
        pr_warn("Failed to cache ksu_file SID: %d\n", err);
        ksu_file_sid = 0;
    } else {
        pr_info("Cached ksu_file SID: %u\n", ksu_file_sid);
    }
}

static bool is_sid_match(const struct cred *cred, u32 cached_sid, const char *fallback_context)
{
    if (!cred) {
        return false;
    }
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 18, 0)
    const struct task_security_struct *tsec = selinux_cred(cred);
#else
    const struct cred_security_struct *tsec = selinux_cred(cred);
#endif
    if (!tsec) {
        return false;
    }

    if (likely(cached_sid != 0)) {
        return tsec->sid == cached_sid;
    }

    struct lsm_context ctx;
    bool result;
    if (__security_secid_to_secctx(tsec->sid, &ctx)) {
        return false;
    }
    result = strncmp(fallback_context, ctx.context, ctx.len) == 0;
    __security_release_secctx(&ctx);
    return result;
}

bool is_task_ksu_domain(struct task_struct *t, const struct cred *cred)
{
    if (ksu_selinux_use_android_policy())
        return is_sid_match(cred, cached_su_sid, KERNEL_SU_CONTEXT);
    return fallback_is_task_ksu_domain(t, cred);
}

bool is_ksu_domain(void)
{
    return is_task_ksu_domain(current, current_cred());
}

bool is_task_zygote(struct task_struct *t, const struct cred *cred)
{
    if (ksu_selinux_use_android_policy())
        return is_sid_match(cred, cached_zygote_sid, ZYGOTE_CONTEXT);
    return fallback_is_task_zygote(t, cred);
}

bool is_zygote(const struct cred *cred)
{
    if (ksu_selinux_use_android_policy())
        return is_sid_match(cred, cached_zygote_sid, ZYGOTE_CONTEXT);
    return fallback_is_current_zygote(cred);
}

bool is_init(const struct cred *cred)
{
    if (ksu_selinux_use_android_policy())
        return is_sid_match(cred, cached_init_sid, INIT_CONTEXT);
    return fallback_is_current_init();
}

bool is_task_adbd(struct task_struct *t, const struct cred *cred)
{
    if (ksu_selinux_use_android_policy())
        return is_sid_match(cred, cached_adbd_sid, ADBD_CONTEXT);
    return fallback_is_task_adbd(t, cred);
}

bool is_adbd(const struct cred *cred)
{
    return is_task_adbd(current, cred);
}

void escape_to_root_for_adb_root(void)
{
    struct cred *cred;

    if (!ksu_selinux_use_android_policy())
        return;

    cred = prepare_creds();
    if (!cred) {
        pr_err("Failed to prepare adbd's creds!\n");
        return;
    }

    if (transive_to_domain(KERNEL_SU_CONTEXT, cred, true)) {
        pr_err("transive domain failed.\n");
        abort_creds(cred);
        return;
    }
    commit_creds(cred);
}

int ksu_selinux_label_inode(struct inode *inode)
{
    struct inode_security_struct *wrapper_sec;

    if (!ksu_selinux_use_android_policy() || !ksu_file_sid)
        return 0;

    wrapper_sec = ksu_selinux_inode(inode);
    if (IS_ERR(wrapper_sec))
        return PTR_ERR(wrapper_sec);
    if (wrapper_sec)
        wrapper_sec->sid = ksu_file_sid;
    return 0;
}

bool ksu_selinux_wrapper_fd_ready(void)
{
    if (!ksu_selinux_use_android_policy())
        return true;
    return ksu_file_sid != 0;
}

bool ksu_selinux_has_load_policy_perm(void)
{
    if (!ksu_selinux_use_android_policy())
        return current_uid().val == 0;
    return ksu_avc_has_perm_compat(current_sid(), SECINITSID_SECURITY, SECCLASS_SECURITY, SECURITY__LOAD_POLICY,
                                   NULL) == 0;
}

#else /* !KSU_HAS_SELINUX */

bool ksu_selinux_initialized(void)
{
    return false;
}

bool ksu_selinux_use_android_policy(void)
{
    return false;
}

bool is_task_ksu_domain(struct task_struct *t, const struct cred *cred)
{
    return fallback_is_task_ksu_domain(t, cred);
}

bool is_ksu_domain(void)
{
    return fallback_is_task_ksu_domain(current, current_cred());
}

bool is_task_zygote(struct task_struct *t, const struct cred *cred)
{
    return fallback_is_task_zygote(t, cred);
}

bool is_zygote(const struct cred *cred)
{
    return fallback_is_current_zygote(cred);
}

bool is_init(const struct cred *cred)
{
    return fallback_is_current_init();
}

bool is_task_adbd(struct task_struct *t, const struct cred *cred)
{
    return fallback_is_task_adbd(t, cred);
}

bool is_adbd(const struct cred *cred)
{
    return fallback_is_task_adbd(current, cred);
}

int ksu_selinux_label_inode(struct inode *inode)
{
    return 0;
}

bool ksu_selinux_wrapper_fd_ready(void)
{
    return true;
}

bool ksu_selinux_has_load_policy_perm(void)
{
    return current_uid().val == 0;
}

#endif /* KSU_HAS_SELINUX */
