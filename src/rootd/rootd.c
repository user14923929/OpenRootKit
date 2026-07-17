/*
 * OpenRootKit - src/rootd/rootd.c
 *
 * rootd: the root daemon (PID not 1, but launched from init).
 * Listens on a Unix socket, handles su/sudo requests,
 * consults the policy engine, and notifies the companion app.
 *
 * Lifecycle:
 *   1. Launched by init_patch early in boot
 *   2. Binds to ORK_DAEMON_SOCK
 *   3. Mounts module overlays
 *   4. Enters accept() loop, spawning a thread per connection
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "ork.h"
#include "ipc.h"
#include "policy.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/socket.h>

/* ─── Connection handler context ────────────────────────────────── */
typedef struct {
    int     fd;
    uid_t   peer_uid;   /* SO_PEERCRED uid */
    pid_t   peer_pid;   /* SO_PEERCRED pid */
} conn_ctx_t;

/* ─── Forward declarations ───────────────────────────────────────── */
static void  daemonize(void);
static void  setup_rundir(void);
static void  mount_modules(void);
static void *handle_connection(void *arg);
static void  handle_su_req(int fd, const ork_msg_hdr_t *hdr,
                           const conn_ctx_t *ctx);
static void  handle_sudo_req(int fd, const ork_msg_hdr_t *hdr,
                              const conn_ctx_t *ctx);
static void  handle_status_req(int fd);
static void  send_response(int fd, ork_status_t status, const char *msg);
static int   get_peer_creds(int fd, uid_t *uid, gid_t *gid, pid_t *pid);
static void  sig_handler(int sig);

static volatile int g_running = 1;

/* ─── Entry point ────────────────────────────────────────────────── */
int main(int argc, char **argv)
{
    ORK_UNUSED(argc);
    ORK_UNUSED(argv);

    /* Must run as root */
    if (getuid() != 0) {
        fprintf(stderr, "rootd: must be run as root\n");
        return EXIT_FAILURE;
    }

    daemonize();
    ork_log_init(ORK_LOG_PATH, LOG_INFO);
    ork_log(LOG_INFO, "rootd v%s starting", ORK_VERSION_STR);

    signal(SIGTERM, sig_handler);
    signal(SIGINT,  sig_handler);
    signal(SIGPIPE, SIG_IGN);

    setup_rundir();
    policy_load(ORK_POLICY_PATH);
    mount_modules();

    int listen_fd = ork_ipc_listen();
    if (listen_fd < 0) {
        ork_log(LOG_ERROR, "rootd: failed to create socket, aborting");
        return EXIT_FAILURE;
    }

    ork_log(LOG_INFO, "rootd: listening on %s", ORK_DAEMON_SOCK);

    while (g_running) {
        int client_fd = accept(listen_fd, NULL, NULL);
        if (client_fd < 0) {
            if (errno == EINTR) continue;
            ork_log(LOG_ERROR, "rootd: accept() error: %s", strerror(errno));
            break;
        }

        conn_ctx_t *ctx = calloc(1, sizeof(conn_ctx_t));
        if (!ctx) {
            close(client_fd);
            continue;
        }
        ctx->fd = client_fd;
        get_peer_creds(client_fd, &ctx->peer_uid, NULL, &ctx->peer_pid);

        pthread_t tid;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&tid, &attr, handle_connection, ctx) != 0) {
            ork_log(LOG_ERROR, "rootd: pthread_create failed: %s",
                    strerror(errno));
            close(client_fd);
            free(ctx);
        }
        pthread_attr_destroy(&attr);
    }

    close(listen_fd);
    unlink(ORK_DAEMON_SOCK);
    ork_log(LOG_INFO, "rootd: exiting");
    ork_log_close();
    return EXIT_SUCCESS;
}

/* ─── Per-connection thread ──────────────────────────────────────── */
static void *handle_connection(void *arg)
{
    conn_ctx_t *ctx = arg;
    int         fd  = ctx->fd;

    ork_dbg("rootd: connection from uid=%d pid=%d",
            ctx->peer_uid, ctx->peer_pid);

    ork_msg_hdr_t hdr;
    if (ork_ipc_recv_hdr(fd, &hdr) < 0)
        goto done;

    switch ((ork_req_type_t)hdr.type) {
    case ORK_REQ_SU:     handle_su_req(fd, &hdr, ctx);   break;
    case ORK_REQ_SUDO:   handle_sudo_req(fd, &hdr, ctx); break;
    case ORK_REQ_STATUS: handle_status_req(fd);            break;
    default:
        ork_log(LOG_WARN, "rootd: unknown request type %d", hdr.type);
        send_response(fd, ORK_ERR_PROTO, "unknown request type");
        break;
    }

done:
    close(fd);
    free(ctx);
    return NULL;
}

/* ─── Handle ORK_REQ_SU ──────────────────────────────────────────── */
static void handle_su_req(int fd, const ork_msg_hdr_t *hdr,
                           const conn_ctx_t *ctx)
{
    if (hdr->payload_len != sizeof(ork_su_req_t)) {
        send_response(fd, ORK_ERR_PROTO, "bad payload size");
        return;
    }

    ork_su_req_t req;
    if (ork_read_full(fd, &req, sizeof(req)) < 0)
        return;

    /* Sanity: caller_uid must match socket peer */
    if (req.caller_uid != ctx->peer_uid) {
        ork_log(LOG_WARN, "rootd: su uid mismatch claim=%d peer=%d",
                req.caller_uid, ctx->peer_uid);
        send_response(fd, ORK_ERR_DENIED, "uid mismatch");
        return;
    }

    ork_log(LOG_INFO, "rootd: su request from uid=%d pkg=%s -> uid=%d",
            req.caller_uid, req.caller_pkg, req.target_uid);

    ork_policy_decision_t decision =
        policy_check_su(req.caller_pkg, req.caller_uid);

    switch (decision) {
    case ORK_POLICY_ALLOW:
        ork_log(LOG_INFO, "rootd: su ALLOW %s", req.caller_pkg);
        send_response(fd, ORK_OK, "allowed");
        break;

    case ORK_POLICY_DENY:
        ork_log(LOG_WARN, "rootd: su DENY %s", req.caller_pkg);
        send_response(fd, ORK_ERR_DENIED, "denied by policy");
        break;

    case ORK_POLICY_PROMPT:
        /*
         * TODO: send a notification to the companion app and
         * block until the user responds (with a timeout).
         * For now, deny if no UI available.
         */
        ork_log(LOG_INFO, "rootd: su PROMPT %s (UI not ready, denying)",
                req.caller_pkg);
        send_response(fd, ORK_ERR_DENIED, "awaiting user prompt");
        break;
    }
}

/* ─── Handle ORK_REQ_SUDO ────────────────────────────────────────── */
static void handle_sudo_req(int fd, const ork_msg_hdr_t *hdr,
                              const conn_ctx_t *ctx)
{
    if (hdr->payload_len != sizeof(ork_sudo_req_t)) {
        send_response(fd, ORK_ERR_PROTO, "bad payload size");
        return;
    }

    ork_sudo_req_t req;
    if (ork_read_full(fd, &req, sizeof(req)) < 0)
        return;

    if (req.caller_uid != ctx->peer_uid) {
        ork_log(LOG_WARN, "rootd: sudo uid mismatch claim=%d peer=%d",
                req.caller_uid, ctx->peer_uid);
        send_response(fd, ORK_ERR_DENIED, "uid mismatch");
        return;
    }

    ork_log(LOG_INFO, "rootd: sudo request from uid=%d pkg=%s cmd='%s'",
            req.caller_uid, req.caller_pkg, req.command);

    ork_policy_decision_t decision =
        policy_check_sudo(req.caller_pkg, req.caller_uid, req.command);

    switch (decision) {
    case ORK_POLICY_ALLOW:
        ork_log(LOG_INFO, "rootd: sudo ALLOW %s -> '%s'",
                req.caller_pkg, req.command);
        send_response(fd, ORK_OK, "allowed");
        break;

    case ORK_POLICY_DENY:
        ork_log(LOG_WARN, "rootd: sudo DENY %s -> '%s'",
                req.caller_pkg, req.command);
        send_response(fd, ORK_ERR_DENIED, "denied by policy");
        break;

    case ORK_POLICY_PROMPT:
        ork_log(LOG_INFO, "rootd: sudo PROMPT %s (UI not ready, denying)",
                req.caller_pkg);
        send_response(fd, ORK_ERR_DENIED, "awaiting user prompt");
        break;
    }
}

/* ─── Handle ORK_REQ_STATUS ──────────────────────────────────────── */
static void handle_status_req(int fd)
{
    char msg[256];
    snprintf(msg, sizeof(msg), "rootd v%s running, pid=%d",
             ORK_VERSION_STR, (int)getpid());
    send_response(fd, ORK_OK, msg);
}

/* ─── Send a response back to caller ────────────────────────────── */
static void send_response(int fd, ork_status_t status, const char *msg)
{
    ork_response_t resp;
    memset(&resp, 0, sizeof(resp));
    resp.status = (uint8_t)status;
    if (msg)
        strncpy(resp.message, msg, sizeof(resp.message) - 1);

    ork_ipc_send_msg(fd, ORK_REQ_STATUS /* reuse type field */,
                     &resp, sizeof(resp));
}

/* ─── Read SO_PEERCRED ───────────────────────────────────────────── */
static int get_peer_creds(int fd, uid_t *uid, gid_t *gid, pid_t *pid)
{
    struct ucred cred;
    socklen_t    len = sizeof(cred);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) < 0)
        return -1;
    if (uid) *uid = cred.uid;
    if (gid) *gid = cred.gid;
    if (pid) *pid = cred.pid;
    return 0;
}

/* ─── Setup /dev/.ork runtime directory ──────────────────────────── */
static void setup_rundir(void)
{
    mkdir(ORK_RUNDIR, 0700);
    chown(ORK_RUNDIR, 0, 0);
    mkdir(ORK_TMPDIR, 0700);
    chown(ORK_TMPDIR, 0, 0);
}

/* ─── Mount module overlayfs layers ─────────────────────────────── */
static void mount_modules(void)
{
    /*
     * TODO: iterate ORK_MODULES_DIR, build overlayfs lowerdir
     * chain and mount over /system, /vendor, etc.
     * For now, just log.
     */
    ork_log(LOG_INFO, "rootd: module mounting not yet implemented");
}

/* ─── Double-fork daemonize ──────────────────────────────────────── */
static void daemonize(void)
{
    pid_t pid = fork();
    if (pid < 0) exit(EXIT_FAILURE);
    if (pid > 0) exit(EXIT_SUCCESS);   /* parent exits */

    setsid();

    pid = fork();
    if (pid < 0) exit(EXIT_FAILURE);
    if (pid > 0) exit(EXIT_SUCCESS);   /* first child exits */

    /* Redirect std fds to /dev/null */
    int devnull = open("/dev/null", O_RDWR);
    if (devnull >= 0) {
        dup2(devnull, STDIN_FILENO);
        dup2(devnull, STDOUT_FILENO);
        dup2(devnull, STDERR_FILENO);
        if (devnull > STDERR_FILENO) close(devnull);
    }
}

static void sig_handler(int sig)
{
    ORK_UNUSED(sig);
    g_running = 0;
}