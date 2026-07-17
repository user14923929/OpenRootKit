/*
 * OpenRootKit - src/su/su.c
 *
 * su: request a root (or arbitrary uid) shell/command.
 * Works like classic `su` but routes through rootd for policy decisions.
 *
 * Usage:
 *   su [options] [user [command [args...]]]
 *
 *   -c CMD   execute CMD as the target user
 *   -s SHELL use SHELL instead of default
 *   -p       preserve environment
 *   -l       simulate login shell (set HOME, SHELL, USER, PATH)
 *   -h       show help
 *   -v       show version
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "ork.h"
#include "ipc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <pwd.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <getopt.h>

#define DEFAULT_SHELL "/system/bin/sh"
#define DEFAULT_PATH  "/system/bin:/system/xbin:/sbin"

/* ─── Options parsed from argv ───────────────────────────────────── */
typedef struct {
    uid_t  target_uid;
    gid_t  target_gid;
    char  *shell;
    char  *command;       /* -c CMD */
    bool   preserve_env;
    bool   login_shell;
    int    argc_extra;    /* remaining args after -- */
    char **argv_extra;
} su_opts_t;

/* ─── Forward declarations ───────────────────────────────────────── */
static void     usage(void);
static int      parse_opts(int argc, char **argv, su_opts_t *opts);
static int      ask_daemon(const su_opts_t *opts);
static int      exec_shell(const su_opts_t *opts);
static char    *get_caller_pkg(void);

/* ─── Entry point ────────────────────────────────────────────────── */
int main(int argc, char **argv)
{
    ork_log_init(NULL, LOG_INFO);   /* logcat only until rootd approves */

    su_opts_t opts = {
        .target_uid  = 0,
        .target_gid  = 0,
        .shell       = DEFAULT_SHELL,
        .command     = NULL,
        .preserve_env = false,
        .login_shell  = false,
    };

    if (parse_opts(argc, argv, &opts) != 0)
        return EXIT_FAILURE;

    /* Contact rootd and get a decision */
    if (ask_daemon(&opts) != 0) {
        fprintf(stderr, "su: permission denied\n");
        return EXIT_FAILURE;
    }

    /* rootd approved — actually switch uid/gid and exec */
    return exec_shell(&opts);
}

/* ─── Argument parsing ───────────────────────────────────────────── */
static void usage(void)
{
    fprintf(stderr,
        "Usage: su [options] [user [command [args...]]]\n"
        "\n"
        "Options:\n"
        "  -c CMD      execute CMD as target user\n"
        "  -s SHELL    use SHELL instead of default (%s)\n"
        "  -p          preserve current environment\n"
        "  -l          simulate login shell\n"
        "  -h          show this help\n"
        "  -v          show version (%s)\n"
        "\n"
        "If user is omitted, root (uid=0) is assumed.\n",
        DEFAULT_SHELL, ORK_VERSION_STR);
}

static int parse_opts(int argc, char **argv, su_opts_t *opts)
{
    int c;
    while ((c = getopt(argc, argv, "c:s:plhv")) != -1) {
        switch (c) {
        case 'c': opts->command      = optarg; break;
        case 's': opts->shell        = optarg; break;
        case 'p': opts->preserve_env = true;   break;
        case 'l': opts->login_shell  = true;   break;
        case 'h': usage(); exit(EXIT_SUCCESS);
        case 'v':
            printf("su (OpenRootKit %s)\n", ORK_VERSION_STR);
            exit(EXIT_SUCCESS);
        default:
            usage();
            return -1;
        }
    }

    /* Optional positional: target user */
    if (optind < argc) {
        const char *user = argv[optind++];
        struct passwd *pw;

        /* Try numeric uid first */
        char *end;
        long uid = strtol(user, &end, 10);
        if (*end == '\0') {
            opts->target_uid = (uid_t)uid;
            pw = getpwuid(opts->target_uid);
        } else {
            pw = getpwnam(user);
            if (!pw) {
                fprintf(stderr, "su: unknown user: %s\n", user);
                return -1;
            }
            opts->target_uid = pw->pw_uid;
        }

        if (pw) {
            opts->target_gid = pw->pw_gid;
            if (!opts->command && strcmp(opts->shell, DEFAULT_SHELL) == 0)
                opts->shell = pw->pw_shell;
        }
    }

    opts->argc_extra = argc - optind;
    opts->argv_extra = argv + optind;

    return 0;
}

/* ─── Daemon communication ───────────────────────────────────────── */
static int ask_daemon(const su_opts_t *opts)
{
    int fd = ork_ipc_connect();
    if (fd < 0)
        return -1;

    ork_su_req_t req;
    memset(&req, 0, sizeof(req));
    req.caller_pid = getpid();
    req.caller_uid = getuid();
    req.target_uid = opts->target_uid;
    req.target_gid = opts->target_gid;

    char *pkg = get_caller_pkg();
    if (pkg) {
        strncpy(req.caller_pkg, pkg, sizeof(req.caller_pkg) - 1);
        free(pkg);
    }

    if (ork_ipc_send_msg(fd, ORK_REQ_SU, &req, sizeof(req)) < 0) {
        close(fd);
        return -1;
    }

    ork_msg_hdr_t hdr;
    if (ork_ipc_recv_hdr(fd, &hdr) < 0) {
        close(fd);
        return -1;
    }

    ork_response_t resp;
    memset(&resp, 0, sizeof(resp));
    if (hdr.payload_len > 0 && hdr.payload_len <= sizeof(resp))
        ork_read_full(fd, &resp, hdr.payload_len);

    close(fd);

    if (resp.status != ORK_OK) {
        if (resp.message[0])
            fprintf(stderr, "su: %s\n", resp.message);
        return -1;
    }

    return 0;
}

/* ─── Execute the shell / command ────────────────────────────────── */
static int exec_shell(const su_opts_t *opts)
{
    /* Switch to target uid/gid */
    if (setgid(opts->target_gid) != 0) {
        perror("su: setgid");
        return EXIT_FAILURE;
    }
    if (setuid(opts->target_uid) != 0) {
        perror("su: setuid");
        return EXIT_FAILURE;
    }

    /* Build argv for exec */
    char *exec_argv[4];
    int   i = 0;

    if (opts->login_shell) {
        /* argv[0] = "-sh" for login shell behaviour */
        static char login_name[256];
        snprintf(login_name, sizeof(login_name), "-%s",
                 strrchr(opts->shell, '/') ? strrchr(opts->shell, '/') + 1
                                           : opts->shell);
        exec_argv[i++] = login_name;
    } else {
        exec_argv[i++] = opts->shell;
    }

    if (opts->command) {
        exec_argv[i++] = "-c";
        exec_argv[i++] = opts->command;
    }

    exec_argv[i] = NULL;

    if (!opts->preserve_env) {
        struct passwd *pw = getpwuid(opts->target_uid);
        if (opts->login_shell && pw) {
            setenv("HOME",  pw->pw_dir,  1);
            setenv("SHELL", pw->pw_shell, 1);
            setenv("USER",  pw->pw_name,  1);
        }
        setenv("PATH", DEFAULT_PATH, 1);
    }

    execv(opts->shell, exec_argv);
    perror("su: execv");
    return EXIT_FAILURE;
}

/* ─── Resolve caller package name from /proc/<pid>/cmdline ──────── */
static char *get_caller_pkg(void)
{
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/cmdline", (int)getpid());

    FILE *f = fopen(path, "r");
    if (!f) return NULL;

    char buf[256] = {0};
    fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);

    /* cmdline is null-separated; first field is the package/process name */
    if (buf[0] == '\0') return NULL;
    return strdup(buf);
}