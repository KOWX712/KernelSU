use anyhow::Result;
use log::{info, warn};
use std::fs;
use std::process::Command;
use std::thread;
use std::time::Duration;

use crate::utils;

fn is_ksu_fd_target(target: &str) -> bool {
    target.contains("[ksu_driver")
        || target.contains("[ksu_fdwrapper]")
        || target.contains("[ksu_uid_policy]")
        || target.contains("[ksu_sulog]")
}

fn is_zombie(pid: i32) -> bool {
    let stat_path = format!("/proc/{pid}/stat");
    let Ok(stat) = fs::read_to_string(stat_path) else {
        return true;
    };
    let Some(after_comm) = stat.rsplit_once(')').map(|(_, rest)| rest.trim_start()) else {
        return false;
    };
    matches!(after_comm.as_bytes().first(), Some(b'Z' | b'X'))
}

/// Find PIDs of live processes running in the KernelSU su domain (u:r:ksu:s0).
/// Returns a list of PIDs excluding our own.
fn find_su_domain_pids() -> Vec<i32> {
    let my_pid = std::process::id() as i32;
    let mut pids = Vec::new();

    let Ok(entries) = fs::read_dir("/proc") else {
        return pids;
    };

    for entry in entries.flatten() {
        let name = entry.file_name();
        let Some(pid) = name.to_str().and_then(|s| s.parse::<i32>().ok()) else {
            continue;
        };
        if pid == my_pid || is_zombie(pid) {
            continue;
        }

        let attr_path = format!("/proc/{pid}/attr/current");
        if let Ok(context) = fs::read_to_string(&attr_path) {
            let context = context.trim().trim_end_matches('\0');
            if context == "u:r:ksu:s0" {
                pids.push(pid);
            }
        }
    }

    pids
}

/// Find PIDs holding KernelSU driver, wrapper, sulog or UID policy file descriptors.
/// Returns a list of PIDs excluding our own.
fn find_ksu_fd_holders() -> Vec<i32> {
    let my_pid = std::process::id() as i32;
    let mut pids = Vec::new();

    let Ok(entries) = fs::read_dir("/proc") else {
        return pids;
    };

    for entry in entries.flatten() {
        let name = entry.file_name();
        let Some(pid) = name.to_str().and_then(|s| s.parse::<i32>().ok()) else {
            continue;
        };
        if pid == my_pid {
            continue;
        }

        let fd_dir = format!("/proc/{pid}/fd");
        let Ok(fds) = fs::read_dir(&fd_dir) else {
            continue;
        };

        for fd_entry in fds.flatten() {
            let link_path = fd_entry.path();
            if let Ok(target) = fs::read_link(&link_path) {
                let target_str = target.to_string_lossy();
                if is_ksu_fd_target(&target_str) {
                    pids.push(pid);
                    break;
                }
            }
        }
    }

    pids
}

fn kill_pids(pids: &[i32], signal: i32) {
    for &pid in pids {
        unsafe {
            libc::kill(pid, signal);
        }
    }
}

fn kill_and_drain_ksu_users() {
    const MAX_WAIT_ATTEMPTS: usize = 40;
    const WAIT_INTERVAL: Duration = Duration::from_millis(50);

    for attempt in 0..MAX_WAIT_ATTEMPTS {
        let su_pids = find_su_domain_pids();
        if !su_pids.is_empty() {
            if attempt == 0 {
                info!(
                    "unload: found {} su domain processes, sending SIGKILL",
                    su_pids.len()
                );
            }
            kill_pids(&su_pids, libc::SIGKILL);
        }

        let fd_pids = find_ksu_fd_holders();
        if !fd_pids.is_empty() {
            if attempt == 0 {
                info!(
                    "unload: found {} processes holding ksu fds, sending SIGKILL",
                    fd_pids.len()
                );
            }
            kill_pids(&fd_pids, libc::SIGKILL);
        }

        if su_pids.is_empty() && fd_pids.is_empty() {
            return;
        }

        thread::sleep(WAIT_INTERVAL);
    }

    warn!("unload: timed out waiting for su processes or ksu fd holders to exit");
}

/// Close KernelSU driver, wrapper, sulog and UID policy fds held by the current process.
fn close_ksu_fds() {
    let Ok(entries) = fs::read_dir("/proc/self/fd") else {
        return;
    };

    for entry in entries.flatten() {
        let Ok(fd) = entry.file_name().to_string_lossy().parse::<i32>() else {
            continue;
        };
        if let Ok(target) = fs::read_link(entry.path()) {
            let target_str = target.to_string_lossy();
            if is_ksu_fd_target(&target_str) {
                info!("unload: closing fd {fd} -> {target_str}");
                unsafe {
                    libc::close(fd);
                }
            }
        }
    }
}

pub fn unload() -> Result<()> {
    const MAX_DELETE_ATTEMPTS: usize = 20;

    info!("unload: starting KernelSU unload sequence");

    // 0. Ignore SIGHUP/SIGPIPE and daemonize out of the caller's terminal,
    // session, mount namespace and cgroup before running `stop`. Otherwise,
    // killing the calling app (e.g. Termux) delivers SIGHUP and terminates us
    // before `delete_module` and `start` run.
    unsafe {
        libc::signal(libc::SIGHUP, libc::SIG_IGN);
        libc::signal(libc::SIGPIPE, libc::SIG_IGN);
    }

    utils::daemonize_with(false, || -> Result<()> {
        if let Err(e) = utils::switch_mnt_ns(1) {
            warn!("unload: failed to switch to init mount namespace: {e}");
        }
        if let Err(e) = rustix::process::chdir("/") {
            warn!("unload: failed to chdir to /: {e}");
        }
        Ok(())
    })?;

    unsafe {
        libc::setsid();
    }
    utils::switch_cgroups();

    // 1. stop (Android init stop command - stops all services)
    info!("unload: stopping Android services...");
    let _ = Command::new("stop").status();

    // 2. Kill all su domain processes and processes holding ksu fds (except ourselves)
    info!("unload: killing su domain processes and ksu fd holders...");
    kill_and_drain_ksu_users();

    // 3. Close all our own KernelSU fds
    info!("unload: closing all ksu fds...");
    close_ksu_fds();

    // 4. delete_module("kernelsu") - retry briefly in case delayed_fput is
    // still releasing module references from recently killed processes.
    info!("unload: removing kernelsu module...");
    for attempt in 0..MAX_DELETE_ATTEMPTS {
        match rustix::system::delete_module(c"kernelsu", 0) {
            Ok(()) => {
                info!("unload: kernelsu module removed");
                break;
            }
            Err(rustix::io::Errno::AGAIN) if attempt + 1 < MAX_DELETE_ATTEMPTS => {
                thread::sleep(Duration::from_millis(100));
                kill_and_drain_ksu_users();
                close_ksu_fds();
            }
            Err(e) => {
                warn!("unload: delete_module kernelsu failed: {e}");
                break;
            }
        }
    }

    // 5. start (Android init start command - restarts all services)
    info!("unload: restarting Android services...");
    let _ = Command::new("start").status();

    // 6. Exit
    info!("unload: done, exiting ksud");
    std::process::exit(0);
}
