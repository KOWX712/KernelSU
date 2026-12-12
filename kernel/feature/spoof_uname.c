#include <linux/printk.h>
#include <linux/rwsem.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/uaccess.h>
#include <linux/utsname.h> // utsname() and uts_sem

#include "klog.h" // IWYU pragma: keep
#include "feature/spoof_uname.h"

static char original_release_buf[65] = { 0 };
static char original_version_buf[65] = { 0 };
static bool uname_spoofed = false;

void ksu_restore_spoofed_uname(void)
{
    struct new_utsname *u;

    if (!uname_spoofed || original_release_buf[0] == '\0')
        return;

    u = utsname();
    if (!u)
        return;

    down_write(&uts_sem);
    strscpy(u->release, original_release_buf, sizeof(u->release));
    strscpy(u->version, original_version_buf, sizeof(u->version));
    up_write(&uts_sem);
    uname_spoofed = false;
    pr_info("sys_reboot: restored original uname: %s - %s\n", original_release_buf, original_version_buf);
}

// WARNING!!! triple ptr zone! ***
int ksu_handle_spoof_uname(void __user **arg)
{
    char release_buf[65];
    char version_buf[65];

    // basically void * void __user * void __user *arg
    void ***ppptr = (void ***)arg;

    // user pointer storage
    // init this as zero this still works on 32-on-64 LE
    uint64_t u_pptr = 0;
    uint64_t u_ptr = 0;

    pr_info("sys_reboot: ppptr: 0x%lx \n", (uintptr_t)ppptr);

    // arg here is ***, dereference to pull out **
    if (copy_from_user(&u_pptr, (void __user *)*ppptr, sizeof(u_pptr)))
        return -EFAULT;

    pr_info("sys_reboot: u_pptr: 0x%lx \n", (uintptr_t)u_pptr);

    // now we got the __user **
    // we cannot dereference this as this is __user
    // we just do another copy_from_user to get it
    if (copy_from_user(&u_ptr, (void __user *)(uintptr_t)u_pptr, sizeof(u_ptr)))
        return -EFAULT;

    pr_info("sys_reboot: u_ptr: 0x%lx \n", (uintptr_t)u_ptr);

    // for release
    if (strncpy_from_user(release_buf, (char __user *)(uintptr_t)u_ptr, sizeof(release_buf)) < 0)
        return -EFAULT;
    release_buf[sizeof(release_buf) - 1] = '\0';

    // for version
    if (strncpy_from_user(version_buf, (char __user *)(uintptr_t)(u_ptr + strlen(release_buf) + 1), sizeof(version_buf)) < 0)
        return -EFAULT;
    version_buf[sizeof(version_buf) - 1] = '\0';

    if (original_release_buf[0] == '\0') {
        struct new_utsname *u_curr = utsname();
        // we save current version as the original before modifying
        strscpy(original_release_buf, u_curr->release, sizeof(original_release_buf));
        strscpy(original_version_buf, u_curr->version, sizeof(original_version_buf));
        pr_info("sys_reboot: original uname saved: %s %s\n", original_release_buf, original_version_buf);
    }

    // so user can reset
    if (!strcmp(release_buf, "default")) {
        memcpy(release_buf, original_release_buf, sizeof(release_buf));
    }

    if (!strcmp(version_buf, "default")) {
        memcpy(version_buf, original_version_buf, sizeof(version_buf));
    }

    pr_info("sys_reboot: spoofing kernel to: %s - %s\n", release_buf, version_buf);

    struct new_utsname *u = utsname();

    down_write(&uts_sem);
    strscpy(u->release, release_buf, sizeof(u->release));
    strscpy(u->version, version_buf, sizeof(u->version));
    uname_spoofed = true;
    up_write(&uts_sem);

    return 0;
}
