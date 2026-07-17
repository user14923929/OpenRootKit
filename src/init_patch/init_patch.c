/*
 * OpenRootKit - src/init_patch/init_patch.c
 *
 * init_patch: a small shim that is injected as the real init.
 * It launches rootd early, then exec()s the original /init.
 *
 * Boot flow with OpenRootKit:
 *
 *   Bootloader
 *     └─> kernel
 *           └─> initramfs: /init  (this file, patched in)
 *                 ├─ mkdir /dev/.ork
 *                 ├─ fork+exec rootd
 *                 └─ execv /init.orig  (original Android init)
 *
 * The initramfs is rebuilt by the installer script to rename
 * /init → /init.orig and place this binary as /init.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "ork.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/mount.h>

#define ORIG_INIT     "/init.orig"
#define ROOTD_BIN     "/sbin/rootd"
#define ROOTD_PIDFILE "/dev/.ork/rootd.pid"
#define EARLY_LOG     "/dev/kmsg"

/* ─── Minimal early logger (before rootd/logcat are up) ─────────── */
static void early_log(const char *msg)
{
    int fd = open(EARLY_LOG, O_WRONLY | O_CLOEXEC);
    if (fd >= 0) {
        /* kmsg format: <priority>tag: message\n */
        char buf[512];
        int  n = snprintf(buf, sizeof(buf), "<6>OpenRootKit/init: %s\n", msg);
        write(fd, buf, (size_t)n);
        close(fd);
    }
}

/* ─── Launch rootd ───────────────────────────────────────────────── */
static void launch_rootd(void)
{
    /* Check binary exists */
    if (access(ROOTD_BIN, X_OK) != 0) {
        early_log("rootd binary not found, skipping");
        return;
    }

    pid_t pid = fork();
    if (pid < 0) {
        early_log("fork() failed for rootd");
        return;
    }

    if (pid == 0) {
        /* Child: reset signal mask, exec rootd */
        sigset_t mask;
        sigemptyset(&mask);
        sigprocmask(SIG_SETMASK, &mask, NULL);

        char *const rootd_argv[] = { ROOTD_BIN, NULL };
        char *const rootd_envp[] = { "PATH=/sbin:/system/bin", NULL };
        execve(ROOTD_BIN, rootd_argv, rootd_envp);

        /* execve failed */
        char err[256];
        snprintf(err, sizeof(err), "execve(" ROOTD_BIN ") failed: %s",
                 strerror(errno));
        early_log(err);
        _exit(EXIT_FAILURE);
    }

    /* Parent: write pid file and continue */
    char pid_str[32];
    snprintf(pid_str, sizeof(pid_str), "%d\n", (int)pid);
    int pfd = open(ROOTD_PIDFILE, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC,
                   0600);
    if (pfd >= 0) {
        write(pfd, pid_str, strlen(pid_str));
        close(pfd);
    }

    char msg[128];
    snprintf(msg, sizeof(msg), "rootd launched, pid=%d", (int)pid);
    early_log(msg);
}

/* ─── Prepare runtime directory ──────────────────────────────────── */
static void setup_early_dirs(void)
{
    /* /dev might not be fully populated yet at this point.
     * We mount a tmpfs on /dev if needed, then create our dir.
     */
    struct stat st;
    if (stat("/dev", &st) != 0) {
        early_log("warning: /dev not available yet");
        return;
    }

    mkdir(ORK_RUNDIR, 0700);
    chown(ORK_RUNDIR, 0, 0);
}

/* ─── Entry point ────────────────────────────────────────────────── */
int main(int argc, char **argv, char **envp)
{
    early_log("OpenRootKit init shim " ORK_VERSION_STR " starting");

    setup_early_dirs();
    launch_rootd();

    /* Hand off to the real Android init */
    early_log("exec'ing " ORIG_INIT);

    execve(ORIG_INIT, argv, envp);

    /* Should never reach here */
    char err[256];
    snprintf(err, sizeof(err), "FATAL: execve(" ORIG_INIT ") failed: %s",
             strerror(errno));
    early_log(err);

    /*
     * If we can't exec the real init, the device will hang.
     * Spin forever so the kernel doesn't panic immediately,
     * giving a chance to read the error from dmesg.
     */
    while (1) sleep(60);
    return EXIT_FAILURE;
}
