#ifndef __KSU_H_SELINUX
#define __KSU_H_SELINUX

#include <linux/types.h>
#include <linux/version.h>
#include <linux/cred.h>

#define KERNEL_SU_DOMAIN "ksu"
#define KERNEL_SU_FILE "ksu_file"

#define KERNEL_SU_CONTEXT "u:r:" KERNEL_SU_DOMAIN ":s0"
#define KSU_FILE_CONTEXT "u:object_r:" KERNEL_SU_FILE ":s0"
#define ZYGOTE_CONTEXT "u:r:zygote:s0"
#define INIT_CONTEXT "u:r:init:s0"
#define ADBD_CONTEXT "u:r:adbd:s0"

struct inode;
struct task_struct;

bool ksu_selinux_initialized(void);
bool ksu_selinux_use_android_policy(void);

bool is_task_ksu_domain(struct task_struct *t, const struct cred *cred);
bool is_ksu_domain(void);
bool is_task_zygote(struct task_struct *t, const struct cred *cred);
bool is_zygote(const struct cred *cred);
bool is_init(const struct cred *cred);
bool is_task_adbd(struct task_struct *t, const struct cred *cred);
bool is_adbd(const struct cred *cred);

int ksu_selinux_label_inode(struct inode *inode);
bool ksu_selinux_wrapper_fd_ready(void);
bool ksu_selinux_has_load_policy_perm(void);

#ifdef KSU_HAS_SELINUX

void setup_selinux(const char *, struct cred *);
void setenforce(bool);
bool getenforce(void);
void cache_sid(void);
void apply_kernelsu_rules(void);
int handle_sepolicy(void __user *user_data, u64 data_len);
void setup_ksu_cred(void);
void escape_to_root_for_adb_root(void);

struct inode_security_struct;
struct inode_security_struct *ksu_selinux_inode(const struct inode *inode);

struct super_block;
struct superblock_security_struct;
struct superblock_security_struct *ksu_selinux_superblock(const struct super_block *sb);

#if defined(MODULE) && defined(CONFIG_DEBUG_INFO_BTF)
int __init ksu_selinux_inode_init(void);
#else
static inline int ksu_selinux_inode_init(void)
{
    return 0;
}
#endif

#if defined(MODULE) && defined(CONFIG_DEBUG_INFO_BTF) && LINUX_VERSION_CODE >= KERNEL_VERSION(5, 13, 0)
int ksu_selinux_superblock_init(void);
#else
static inline int ksu_selinux_superblock_init(void)
{
    return 0;
}
#endif

extern u32 ksu_file_sid;

#else /* !KSU_HAS_SELINUX */

static inline void setup_selinux(const char *domain, struct cred *cred)
{
}

static inline void setenforce(bool enforce)
{
}

static inline bool getenforce(void)
{
    return false;
}

static inline void cache_sid(void)
{
}

static inline void apply_kernelsu_rules(void)
{
}

static inline int handle_sepolicy(void __user *user_data, u64 data_len)
{
    return 0;
}

static inline void setup_ksu_cred(void)
{
}

static inline void escape_to_root_for_adb_root(void)
{
}

static inline int ksu_selinux_inode_init(void)
{
    return 0;
}

static inline int ksu_selinux_superblock_init(void)
{
    return 0;
}

#endif /* KSU_HAS_SELINUX */

#endif
