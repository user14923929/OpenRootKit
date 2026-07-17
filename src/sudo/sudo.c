/*
 * OpenRootKit - src/sudo/sudo.c
 *
 * sudo: execute a single command with elevated privileges.
 * Unlike `su`, sudo does NOT give an interactive shell.
 * Each invocation is checked against the policy engine.
 *
 * Usage:
 *   sudo [-u user] [-g group] [-n] [-h] [-v] command [args...]
 *
 *   -u USER   run as USER (default: root)
 *   -g GROUP  run with GROUP as primary group
 *   -n        non-interactive: fail instead of prompting
 *   -l        list allowed commands for caller
 *   -h        show help
 *   -v        show version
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
#include <grp.h>
#include <sys/types.h>
#include <getopt.h>

#define DEFAULT_PATH "/system/bin:/system/xbin:/sbin"

/* ─── Options ────────────────────────────────────────────────────── */
typedef struct {
    uid_t  run_as_uid;
    gid_t  run_as_gid;
    bool   non_interactive;
    bool   list_mode;
    int    cmd_argc;
    char **cmd_argv;
} sudo_opts_t;

/* ─── Forward declarations ───────────────────────────────────────── */
static void   usage(void);
static int    parse_opts(int argc, char **argv, sudo_opts_t *opts);
static int    ask_daemon(const sudo_opts_t *opts);
static int    exec_command(const sudo_opts_t *opts);
static char  *build_command_str(int argc, char **argv);
static char  *get_caller_pkg(void);

/* ─── Entry point ────────────────────────────────────────────────── */
int main(int argc, char **argv)
{
    ork_log_init(NULL, LOG_INFO);

    sudo_opts_t opts = {
        .run_as_uid      = 0,
        .run_as_gid      = 0,
        .non_interactive = false,
        .list_mode       = false,
    };

    if (parse_opts(argc, argv, &opts) != 0)
        return EXIT_FAILURE;

    if (opts.list_mode) {
        /* TODO: query policy and print allowed commands */
        printf("sudo: listing not yet implemented\n");
        return EXIT_SUCCESS;
    }

    if (opts.cmd_argc == 0) {
        fprintf(stderr, "sudo: no command specified\n");
        usage();
        return EXIT_FAILURE;
    }

    if (ask_daemon(&opts) != 0) {
        fprintf(stderr, "sudo: permission denied\n");
        return EXIT_FAILURE;
    }

    return exec_command(&opts);
}

/* ─── Argument parsing ───────────────────────────────────────────── */
static void usage(void)
{
    fprintf(stderr,
        "Usage: sudo [options] command [args...]\n"
        "\n"
        "Options:\n"
        "  -u USER    run command as USER (default: root)\n"
        "  -g GROUP   run with GROUP as primary group\n"
        "  -n         non-interactive mode (never prompt)\n"
        "  -l         list allowed commands\n"
        "  -h         show this help\n"
        "  -v         show version (%s)\n",
        ORK_VERSION_STR);
}

static int parse_opts(int argc, char **argv, sudo_opts_t *opts)
{
    int c;
    while ((c = getopt(argc, argv, "+u:g:nlhv")) != -1) {
        switch (c) {
        case 'u': {
            struct passwd *pw = getpwnam(optarg);
            if (!pw) {
                char *end;
                long uid = strtol(optarg, &end, 10);
                if (*end != '\0') {
                    fprintf(stderr, "sudo: unknown user: %s\n", optarg);
                    return -1;
                }
                opts->run_as_uid = (uid_t)uid;
            } else {
                opts->run_as_uid = pw->pw_uid;
                opts->run_as_gid = pw->pw_gid;
            }
            break;
        }
        case 'g': {
            struct group *gr = getgrnam(optarg);
            if (!gr) {
                char *end;
                long gid = strtol(optarg, &end, 10);
                if (*end != '\0') {
                    fprintf(stderr, "sudo: unknown group: %s\n", optarg);
                    return -1;
                }
                opts->run_as_gid = (gid_t)gid;
            } else {
                opts->run_as_gid = gr->gr_gid;
            }
            break;
        }
        case 'n': opts->non_interactive = true; break;
        case 'l': opts->list_mode       = true; break;
        case 'h': usage(); exit(EXIT_SUCCESS);
        case 'v':
            printf("sudo (OpenRootKit %s)\n", ORK_VERSION_STR);
            exit(EXIT_SUCCESS);
        default:
            usage();
            return -1;
        }
    }

    opts->cmd_argc = argc - optind;
    opts->cmd_argv = argv + optind;
    return 0;
}

/* ─── Daemon communication ───────────────────────────────────────── */
static int ask_daemon(const sudo_opts_t *opts)
{
    int fd = ork_ipc_connect();
    if (fd < 0)
        return -1;

    ork_sudo_req_t req;
    memset(&req, 0, sizeof(req));
    req.caller_pid = getpid();
    req.caller_uid = getuid();
    req.run_as_uid = opts->run_as_uid;

    char *pkg = get_caller_pkg();
    if (pkg) {
        strncpy(req.caller_pkg, pkg, sizeof(req.caller_pkg) - 1);
        free(pkg);
    }

    char *cmd_str = build_command_str(opts->cmd_argc, opts->cmd_argv);
    if (cmd_str) {
        strncpy(req.command, cmd_str, sizeof(req.command) - 1);
        free(cmd_str);
    }

    if (ork_ipc_send_msg(fd, ORK_REQ_SUDO, &req, sizeof(req)) < 0) {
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
            fprintf(stderr, "sudo: %s\n", resp.message);
        return -1;
    }

    return 0;
}

/* ─── Execute the command ────────────────────────────────────────── */
static int exec_command(const sudo_opts_t *opts)
{
    if (setgid(opts->run_as_gid) != 0) {
        perror("sudo: setgid");
        return EXIT_FAILURE;
    }
    if (setuid(opts->run_as_uid) != 0) {
        perror("sudo: setuid");
        return EXIT_FAILURE;
    }

    setenv("PATH", DEFAULT_PATH, 1);

    /*
     * execvp searches PATH — the command might be a plain name
     * like "dumpsys" or a full path like "/system/bin/dumpsys".
     */
    execvp(opts->cmd_argv[0], opts->cmd_argv);
    fprintf(stderr, "sudo: %s: %s\n", opts->cmd_argv[0], strerror(errno));
    return EXIT_FAILURE;
}

/* ─── Build a single string from argv (for policy matching) ─────── */
static char *build_command_str(int argc, char **argv)
{
    if (argc == 0) return NULL;

    size_t total = 0;
    for (int i = 0; i < argc; i++)
        total += strlen(argv[i]) + 1;

    char *buf = malloc(total);
    if (!buf) return NULL;

    buf[0] = '\0';
    for (int i = 0; i < argc; i++) {
        if (i > 0) strcat(buf, " ");
        strcat(buf, argv[i]);
    }
    return buf;
}

/* ─── Resolve caller package ─────────────────────────────────────── */
static char *get_caller_pkg(void)
{
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/cmdline", (int)getpid());

    FILE *f = fopen(path, "r");
    if (!f) return NULL;

    char buf[256] = {0};
    fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);

    if (buf[0] == '\0') return NULL;
    return strdup(buf);
}