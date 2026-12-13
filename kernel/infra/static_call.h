#ifndef __KSU_INFRA_STATIC_CALL_H
#define __KSU_INFRA_STATIC_CALL_H

#include <linux/compiler.h>
#include <linux/static_call.h>

/*
 * Static-call wrappers for invoking dynamically resolved (unexported) kernel
 * functions without indirect branches.
 *
 * On x86_64 with CONFIG_X86_KERNEL_IBT=y, objtool seals ENDBR64 landing pads
 * on kernel functions whose addresses are never taken in-tree; invoking those
 * symbols via C function pointers (call *%rax) triggers a Missing ENDBR BUG().
 * Using Linux static_call emits direct CALL/JMP rel32 instructions patched via
 * __static_call_update(), bypassing IBT completely.
 *
 * On architectures without CONFIG_HAVE_STATIC_CALL (such as arm64/riscv64),
 * <linux/static_call.h> automatically falls back to storing the target pointer
 * in the static_call_key.
 */
#define KSU_DECLARE_STATIC_CALL(name, func) DECLARE_STATIC_CALL(name, func)
#define KSU_DEFINE_STATIC_CALL_NULL(name, func) DEFINE_STATIC_CALL_NULL(name, func)
#define KSU_STATIC_CALL(name) static_call(name)
#define KSU_STATIC_CALL_UPDATE(name, func) static_call_update(name, func)
#define KSU_STATIC_CALL_QUERY(name) static_call_query(name)

#endif /* __KSU_INFRA_STATIC_CALL_H */
