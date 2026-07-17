/*
 * OpenRootKit - Open-source Android root solution
 * Main shared header: types, constants, IPC protocol
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <sys/types.h>

/* ─── Version ─────────────────────────────────────────────────── */
#define ORK_VERSION_MAJOR  0
#define ORK_VERSION_MINOR  1
#define ORK_VERSION_PATCH  0
#define ORK_VERSION_STR    "0.1.0"

/* ─── Paths ────────────────────────────────────────────────────── */
#define ORK_RUNDIR         "/dev/.ork"
#define ORK_DAEMON_SOCK    ORK_RUNDIR "/rootd.sock"
#define ORK_POLICY_PATH    "/data/adb/ork/policy.json"
#define ORK_MODULES_DIR    "/data/adb/ork/modules"
#define ORK_TMPDIR         "/dev/.ork/tmp"
#define ORK_LOG_PATH       "/data/adb/ork/ork.log"

/* ─── IPC protocol ─────────────────────────────────────────────── */
#define ORK_IPC_MAGIC      0x4F524B00u   /* "ORK\0" */
#define ORK_IPC_VERSION    1

/* Request types */
typedef enum {
    ORK_REQ_SU        = 1,   /* request root shell / uid switch     */
    ORK_REQ_SUDO      = 2,   /* request single command as root       */
    ORK_REQ_POLICY    = 3,   /* query/update policy entry            */
    ORK_REQ_MODULE    = 4,   /* install / remove / list modules      */
    ORK_REQ_STATUS    = 5,   /* daemon health / version              */
} ork_req_type_t;

/* Response codes */
typedef enum {
    ORK_OK            = 0,
    ORK_ERR_DENIED    = 1,   /* policy denied                        */
    ORK_ERR_NOAPP     = 2,   /* caller app not in policy             */
    ORK_ERR_PROTO     = 3,   /* protocol error                       */
    ORK_ERR_INTERNAL  = 4,   /* daemon internal error                */
    ORK_ERR_TIMEOUT   = 5,   /* user did not respond in time         */
} ork_status_t;

/* ─── IPC message header (all messages start with this) ─────────── */
typedef struct {
    uint32_t magic;          /* ORK_IPC_MAGIC                        */
    uint8_t  version;        /* ORK_IPC_VERSION                      */
    uint8_t  type;           /* ork_req_type_t                       */
    uint16_t payload_len;    /* length of the payload that follows   */
} __attribute__((packed)) ork_msg_hdr_t;

/* ─── SU request payload ────────────────────────────────────────── */
typedef struct {
    pid_t    caller_pid;
    uid_t    caller_uid;
    uid_t    target_uid;     /* requested uid, usually 0             */
    gid_t    target_gid;
    char     caller_pkg[256];
} ork_su_req_t;

/* ─── SUDO request payload ──────────────────────────────────────── */
typedef struct {
    pid_t    caller_pid;
    uid_t    caller_uid;
    uid_t    run_as_uid;
    char     caller_pkg[256];
    char     command[512];   /* null-terminated command string       */
} ork_sudo_req_t;

/* ─── Generic response ──────────────────────────────────────────── */
typedef struct {
    uint8_t  status;         /* ork_status_t                         */
    char     message[256];   /* human-readable reason (optional)     */
} ork_response_t;

/* ─── Policy entry ──────────────────────────────────────────────── */
typedef enum {
    ORK_POLICY_DENY   = 0,
    ORK_POLICY_ALLOW  = 1,
    ORK_POLICY_PROMPT = 2,   /* ask user each time                   */
} ork_policy_decision_t;

typedef struct {
    char     package[256];
    uid_t    uid;
    uint8_t  su_policy;      /* ork_policy_decision_t for su         */
    uint8_t  sudo_policy;    /* ork_policy_decision_t for sudo       */
    char     sudo_cmds[512]; /* comma-separated allowed commands     */
    bool     notify;         /* show notification on grant           */
    bool     log;            /* write to ork.log                     */
} ork_policy_entry_t;

/* ─── Utility macros ────────────────────────────────────────────── */
#define ORK_ARRAY_SIZE(a)  (sizeof(a) / sizeof((a)[0]))
#define ORK_UNUSED(x)      ((void)(x))

#ifdef NDEBUG
#define ork_dbg(fmt, ...)  do {} while(0)
#else
#define ork_dbg(fmt, ...)  ork_log(LOG_DEBUG, fmt, ##__VA_ARGS__)
#endif

/* ─── Logging (implemented in common/log.c) ─────────────────────── */
#define LOG_DEBUG   0
#define LOG_INFO    1
#define LOG_WARN    2
#define LOG_ERROR   3

void ork_log(int level, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

void ork_log_init(const char *path, int min_level);
void ork_log_close(void);
