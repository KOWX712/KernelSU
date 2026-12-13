// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2026 \xx
 *
 * This file is a downstream extension and NOT affiliated, endorsed by,
 * or maintained by the official KernelSU developers.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 */
#include <linux/atomic.h>
#include <linux/delay.h>
#include <linux/kallsyms.h>
#include <linux/rcupdate.h>
#include <linux/security.h>
#include <linux/version.h>
#include "avc.h"

#include "feature/avc_spoof.h"
#include "policy/feature.h"
#include "klog.h" // IWYU pragma: keep
#include "runtime/ksud_boot.h"
#include "infra/seccomp_cache.h"

#ifdef CONFIG_ARM64
#include "hook/arm64/branch_insn.h"
#endif

/* changelog
 *
 * 20260430 - intercept ksu sid
 *
 */
// init as disabled by default

static bool ksu_avc_spoof_enabled __read_mostly = false;
static u32 ksu_sid __read_mostly = 0;
static u32 priv_app_sid __read_mostly = 0;

static inline int ksu_selinux_get_sids(void)
{
	int err = security_secctx_to_secid("u:r:priv_app:s0:c512,c768", strlen("u:r:priv_app:s0:c512,c768"), &priv_app_sid);
	if (!err)
		pr_info("selinux_hide: priv_app_sid: %u\n", priv_app_sid);

	err = security_secctx_to_secid("u:r:ksu:s0", strlen("u:r:ksu:s0"), &ksu_sid);
	if (err)
		pr_info("selinux_hide: ksu_sid: %u\n", ksu_sid);

	if (!priv_app_sid || !ksu_sid)
		return -1;

	return 0;
}

static __always_inline void ksu_slow_avc_audit_inline(u32 *tsid)
{
	if (unlikely(!ksu_avc_spoof_enabled))
		return;

	// won't happen. this is unreachable if so
	//if (unlikely(!priv_app_sid))
	//	return;

	if (*tsid != ksu_sid)
		return;

	pr_info("selinux_hide: slow_avc_audit: replace tsid: %u with priv_app_sid: %u\n", *tsid, priv_app_sid);
	*tsid = priv_app_sid;
}

#if defined(CONFIG_ARM64)

#ifndef __overloadable
#define __overloadable __attribute__((overloadable))
#endif

struct selinux_state;
static void *slow_avc_audit_fn __read_mostly = NULL;
static struct arm64_branch_patch_site slow_avc_audit_sites[3];
static atomic_t slow_avc_audit_active = ATOMIC_INIT(0);

static int __nocfi __overloadable ksu_slow_avc_audit_handler(u32 ssid, u32 tsid, u16 tclass, u32 requested, u32 audited, u32 denied, int result, struct common_audit_data *a)
{
	int (*orig_fn)(u32 ssid, u32 tsid, u16 tclass, u32 requested, u32 audited, u32 denied, int result, struct common_audit_data *a) = slow_avc_audit_fn;
	int ret;

	atomic_inc(&slow_avc_audit_active);
	ksu_slow_avc_audit_inline(&tsid);
	ret = orig_fn(ssid, tsid, tclass, requested, audited, denied, result, a);
	atomic_dec(&slow_avc_audit_active);
	return ret;
}

static int __nocfi __overloadable ksu_slow_avc_audit_handler(struct selinux_state *state, u32 ssid, u32 tsid, u16 tclass, u32 requested, u32 audited, u32 denied, int result, struct common_audit_data *a)
{
	int (*orig_fn)(struct selinux_state *state, u32 ssid, u32 tsid, u16 tclass, u32 requested, u32 audited, u32 denied, int result, struct common_audit_data *a) = slow_avc_audit_fn;
	int ret;

	atomic_inc(&slow_avc_audit_active);
	ksu_slow_avc_audit_inline(&tsid);
	ret = orig_fn(state, ssid, tsid, tclass, requested, audited, denied, result, a);
	atomic_dec(&slow_avc_audit_active);
	return ret;
}

static int __nocfi __overloadable ksu_slow_avc_audit_handler(struct selinux_state *state, u32 ssid, u32 tsid, u16 tclass, u32 requested, u32 audited, u32 denied, int result, struct common_audit_data *a, unsigned int flags)
{
	int (*orig_fn)(struct selinux_state *state, u32 ssid, u32 tsid, u16 tclass, u32 requested, u32 audited, u32 denied, int result, struct common_audit_data *a, unsigned int flags) = slow_avc_audit_fn;
	int ret;

	atomic_inc(&slow_avc_audit_active);
	ksu_slow_avc_audit_inline(&tsid);
	ret = orig_fn(state, ssid, tsid, tclass, requested, audited, denied, result, a, flags);
	atomic_dec(&slow_avc_audit_active);
	return ret;
}

static int __nocfi __overloadable ksu_slow_avc_audit_handler(u32 ssid, u32 tsid, u16 tclass, u32 requested, u32 audited, u32 denied, int result, struct common_audit_data *a, unsigned int flags)
{
	int (*orig_fn)(u32 ssid, u32 tsid, u16 tclass, u32 requested, u32 audited, u32 denied, int result, struct common_audit_data *a, unsigned int flags) = slow_avc_audit_fn;
	int ret;

	atomic_inc(&slow_avc_audit_active);
	ksu_slow_avc_audit_inline(&tsid);
	ret = orig_fn(ssid, tsid, tclass, requested, audited, denied, result, a, flags);
	atomic_dec(&slow_avc_audit_active);
	return ret;
}

// now choose what we have
static typeof(slow_avc_audit) *ksu_slow_avc_audit_hook __read_mostly = ksu_slow_avc_audit_handler;

static void ksu_init_slow_avc_audit_hook(void)
{
	int ret = ksu_selinux_get_sids();
	if (ret) {
		pr_info("selinux_hide: sid grab fail?\n");
		goto bail;
	}

	*(uintptr_t *)&slow_avc_audit_fn = kallsyms_lookup_name("slow_avc_audit");
	if (!slow_avc_audit_fn)
		goto bail;

//	ret = arm64_bl_patch_everything((uintptr_t)slow_avc_audit_fn, (uintptr_t)ksu_slow_avc_audit_hook);
//	pr_info("avc_spoof: hook slow_avc_audit ret: %d\n", ret);

//	ret = arm64_bl_patch(kallsyms_lookup_name("audit_inode_permission"), 64 * sizeof(uint32_t), kallsyms_lookup_name("slow_avc_audit"), (uintptr_t)ksu_slow_avc_audit_hook);
//	pr_info("avc_spoof: hook on slow_avc_audit on audit_inode_permission ret: %d\n", ret);

	ret = arm64_bl_patch_save(kallsyms_lookup_name("avc_has_extended_perms"), 384 * sizeof(uint32_t), (uintptr_t)slow_avc_audit_fn, (uintptr_t)ksu_slow_avc_audit_hook, &slow_avc_audit_sites[0]);
	pr_info("avc_spoof: hook on slow_avc_audit on avc_has_extended_perms ret: %d\n", ret);

	ret = arm64_bl_patch_save(kallsyms_lookup_name("avc_has_perm_flags"), 384 * sizeof(uint32_t), (uintptr_t)slow_avc_audit_fn, (uintptr_t)ksu_slow_avc_audit_hook, &slow_avc_audit_sites[1]);
	pr_info("avc_spoof: hook on slow_avc_audit on avc_has_perm_flags ret: %d\n", ret);

	ret = arm64_bl_patch_save(kallsyms_lookup_name("avc_has_perm"), 384 * sizeof(uint32_t), (uintptr_t)slow_avc_audit_fn, (uintptr_t)ksu_slow_avc_audit_hook, &slow_avc_audit_sites[2]);
	pr_info("avc_spoof: hook on slow_avc_audit on avc_has_perm ret: %d\n", ret);

bail:
	return;
}

static void ksu_exit_slow_avc_audit_hook(void)
{
	int i;
	bool unpatched = false;

	for (i = 0; i < ARRAY_SIZE(slow_avc_audit_sites); i++) {
		if (slow_avc_audit_sites[i].patched) {
			arm64_branch_unpatch(&slow_avc_audit_sites[i]);
			unpatched = true;
		}
	}

	if (!unpatched)
		return;

	while (atomic_read(&slow_avc_audit_active) > 0)
		msleep(1);

	synchronize_rcu();
#ifdef CONFIG_TASKS_RCU
	synchronize_rcu_tasks();
#endif
}

#elif defined(CONFIG_KPROBES)

#include <linux/kprobes.h>
#include <linux/slab.h>
#include "arch.h"

static struct kprobe *slow_avc_audit_kp;
static int slow_avc_audit_pre_handler(struct kprobe *p, struct pt_regs *regs)
{
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 4, 0)
	u32 *tsid = (u32 *)&PT_REGS_PARM3(regs);
#else
	u32 *tsid = (u32 *)&PT_REGS_PARM2(regs);
#endif
	ksu_slow_avc_audit_inline(tsid);

	return 0;
}

static struct kprobe *__init_kprobe(const char *name, kprobe_pre_handler_t handler)
{
	struct kprobe *kp = kzalloc(sizeof(struct kprobe), GFP_KERNEL);
	if (!kp)
		return NULL;
	kp->symbol_name = name;
	kp->pre_handler = handler;

	int ret = register_kprobe(kp);
	pr_info("%s: register %s kprobe: %d\n", __func__, name, ret);
	if (ret) {
		kfree(kp);
		return NULL;
	}

	return kp;
}

static void __destroy_kprobe(struct kprobe **kp_ptr)
{
	struct kprobe *kp = *kp_ptr;
	if (!kp)
		return;
	unregister_kprobe(kp);
	synchronize_rcu();
	kfree(kp);
	*kp_ptr = NULL;
}

static void ksu_init_slow_avc_audit_hook(void)
{
	int ret = ksu_selinux_get_sids();
	if (ret)
		pr_info("selinux_hide: sid grab fail?\n");

	slow_avc_audit_kp = __init_kprobe("slow_avc_audit", slow_avc_audit_pre_handler);
}

static void ksu_exit_slow_avc_audit_hook(void)
{
	__destroy_kprobe(&slow_avc_audit_kp);
}

#else /* ! CONFIG_KPROBES */

#define ksu_init_slow_avc_audit_hook() do { } while (0)
#define ksu_exit_slow_avc_audit_hook() do { } while (0)

#endif /* ! CONFIG_KPROBES */

void ksu_avc_spoof_enable(void);
void ksu_avc_spoof_disable(void);

static int avc_spoof_feature_get(u64 *value)
{
	*value = ksu_avc_spoof_enabled ? 1 : 0;
	return 0;
}

static int avc_spoof_feature_set(u64 value)
{
	bool enable = value != 0;

	if (enable == ksu_avc_spoof_enabled) {
		pr_info("avc_spoof: no need to change\n");
		return 0;
	}

	ksu_avc_spoof_enabled = enable;

	if (enable)
		ksu_avc_spoof_enable();
	else
		ksu_avc_spoof_disable();

	pr_info("avc_spoof: set to %d\n", enable);

	return 0;
}

static const struct ksu_feature_handler avc_spoof_handler = {
	.feature_id = KSU_FEATURE_AVC_SPOOF,
	.name = "avc_spoof",
	.get_handler = avc_spoof_feature_get,
	.set_handler = avc_spoof_feature_set,
};

void ksu_avc_spoof_disable(void)
{
	ksu_avc_spoof_enabled = false;
	pr_info("avc_spoof: slow_avc_audit spoofing disabled!\n");
}

void ksu_avc_spoof_enable(void)
{
	ksu_avc_spoof_enabled = true;
	pr_info("avc_spoof: slow_avc_audit spoofing enabled!\n");
}

void ksu_avc_spoof_late_init(void)
{
	ksu_avc_spoof_enable();
}

void __init ksu_avc_spoof_init(void)
{
	ksu_init_slow_avc_audit_hook();

	if (ksu_register_feature_handler(&avc_spoof_handler))
		pr_err("Failed to register avc spoof feature handler\n");
}

void __exit ksu_avc_spoof_exit(void)
{
	ksu_avc_spoof_disable();
	ksu_exit_slow_avc_audit_hook();
	ksu_unregister_feature_handler(KSU_FEATURE_AVC_SPOOF);
}
