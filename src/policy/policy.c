/*
 * OpenRootKit - src/policy/policy.c
 *
 * Policy engine: loads and evaluates per-app su/sudo permissions.
 *
 * Policy file format (ORK_POLICY_PATH = /data/adb/ork/policy.json):
 *
 *   {
 *     "version": 1,
 *     "entries": [
 *       {
 *         "package":     "com.example.app",
 *         "uid":         10123,
 *         "su_policy":   "allow",      // allow | deny | prompt
 *         "sudo_policy": "allow",
 *         "sudo_cmds":   ["dumpsys", "/system/bin/pm"],
 *         "notify":      true,
 *         "log":         true
 *       }
 *     ]
 *   }
 *
 * This implementation uses a minimal hand-rolled JSON parser to avoid
 * external library dependencies. For production use, replace with
 * cJSON or similar.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "ork.h"
#include "policy.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>

#define MAX_POLICY_ENTRIES  512
#define MAX_SUDO_CMDS        64

/* ─── Internal storage ───────────────────────────────────────────── */
typedef struct {
    char    package[256];
    uid_t   uid;
    uint8_t su_policy;       /* ork_policy_decision_t */
    uint8_t sudo_policy;
    char    sudo_cmds[MAX_SUDO_CMDS][256];
    int     sudo_cmd_count;
    bool    notify;
    bool    log;
} policy_entry_t;

static policy_entry_t  g_entries[MAX_POLICY_ENTRIES];
static int             g_entry_count = 0;
static pthread_rwlock_t g_lock = PTHREAD_RWLOCK_INITIALIZER;

/* ─── Helpers ────────────────────────────────────────────────────── */
static ork_policy_decision_t parse_decision(const char *s)
{
    if (!s) return ORK_POLICY_DENY;
    if (strcmp(s, "allow")  == 0) return ORK_POLICY_ALLOW;
    if (strcmp(s, "prompt") == 0) return ORK_POLICY_PROMPT;
    return ORK_POLICY_DENY;
}

/*
 * Minimal JSON string extraction.
 * Finds the value of "key" in the JSON object starting at *p.
 * Writes up to max_len bytes into out.
 * Returns pointer past the extracted value, or NULL on failure.
 *
 * NOTE: This is intentionally simple — it handles only flat string
 * values and is not a general JSON parser.
 */
static const char *json_get_str(const char *json, const char *key, char *out,
                                 size_t max_len)
{
    char search[300];
    snprintf(search, sizeof(search), "\"%s\"", key);
    const char *p = strstr(json, search);
    if (!p) return NULL;
    p += strlen(search);
    while (*p == ' ' || *p == ':' || *p == '\t') p++;
    if (*p != '"') return NULL;
    p++;   /* skip opening quote */

    size_t i = 0;
    while (*p && *p != '"' && i < max_len - 1) {
        if (*p == '\\') p++;   /* skip escape prefix */
        out[i++] = *p++;
    }
    out[i] = '\0';
    return (*p == '"') ? p + 1 : NULL;
}

/*
 * Load policy entries from JSON.
 * This is a simplified line-by-line scanner that finds entry blocks.
 * Real implementation should use a proper JSON library.
 */
void policy_load(const char *path)
{
    pthread_rwlock_wrlock(&g_lock);
    g_entry_count = 0;

    FILE *f = fopen(path, "r");
    if (!f) {
        ork_log(LOG_WARN, "policy: file not found: %s (no entries loaded)",
                path);
        pthread_rwlock_unlock(&g_lock);
        return;
    }

    /* Read entire file into memory */
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    rewind(f);

    if (fsize <= 0 || fsize > 1024 * 1024) {
        ork_log(LOG_ERROR, "policy: file too large or empty");
        fclose(f);
        pthread_rwlock_unlock(&g_lock);
        return;
    }

    char *buf = malloc((size_t)fsize + 1);
    if (!buf) {
        fclose(f);
        pthread_rwlock_unlock(&g_lock);
        return;
    }

    fread(buf, 1, (size_t)fsize, f);
    buf[fsize] = '\0';
    fclose(f);

    /*
     * Scan for entry blocks: each entry starts after a '{' that
     * contains "package". We look for "package" keys to identify
     * entry start positions.
     */
    const char *p = buf;
    while ((p = strstr(p, "\"package\"")) != NULL && g_entry_count < MAX_POLICY_ENTRIES) {
        /* Walk backward to find the opening '{' of this entry */
        const char *entry_start = p;
        while (entry_start > buf && *entry_start != '{') entry_start--;
        if (*entry_start != '{') { p++; continue; }

        /* Find the closing '}' */
        const char *entry_end = p;
        int depth = 0;
        while (*entry_end) {
            if (*entry_end == '{') depth++;
            else if (*entry_end == '}') { depth--; if (depth <= 0) break; }
            entry_end++;
        }
        if (*entry_end != '}') break;

        /* Copy entry block to a temp buffer */
        size_t entry_len = (size_t)(entry_end - entry_start) + 1;
        char *entry_buf = malloc(entry_len + 1);
        if (!entry_buf) break;
        memcpy(entry_buf, entry_start, entry_len);
        entry_buf[entry_len] = '\0';

        /* Parse fields */
        policy_entry_t *e = &g_entries[g_entry_count];
        memset(e, 0, sizeof(*e));

        char tmp[256];

        json_get_str(entry_buf, "package", e->package, sizeof(e->package));

        if (json_get_str(entry_buf, "uid", tmp, sizeof(tmp)))
            e->uid = (uid_t)atoi(tmp);

        if (json_get_str(entry_buf, "su_policy", tmp, sizeof(tmp)))
            e->su_policy = (uint8_t)parse_decision(tmp);

        if (json_get_str(entry_buf, "sudo_policy", tmp, sizeof(tmp)))
            e->sudo_policy = (uint8_t)parse_decision(tmp);

        if (json_get_str(entry_buf, "notify", tmp, sizeof(tmp)))
            e->notify = (strcmp(tmp, "true") == 0);

        if (json_get_str(entry_buf, "log", tmp, sizeof(tmp)))
            e->log = (strcmp(tmp, "true") == 0);

        /* Parse sudo_cmds array (simplified: find each quoted string inside [...]) */
        const char *cmds_key = strstr(entry_buf, "\"sudo_cmds\"");
        if (cmds_key) {
            const char *arr_start = strchr(cmds_key, '[');
            const char *arr_end   = arr_start ? strchr(arr_start, ']') : NULL;
            if (arr_start && arr_end) {
                const char *cp = arr_start + 1;
                while (cp < arr_end && e->sudo_cmd_count < MAX_SUDO_CMDS) {
                    while (cp < arr_end && *cp != '"') cp++;
                    if (cp >= arr_end) break;
                    cp++;   /* skip opening quote */
                    int ci = 0;
                    while (cp < arr_end && *cp != '"' &&
                           ci < (int)sizeof(e->sudo_cmds[0]) - 1)
                        e->sudo_cmds[e->sudo_cmd_count][ci++] = *cp++;
                    e->sudo_cmds[e->sudo_cmd_count][ci] = '\0';
                    if (ci > 0) e->sudo_cmd_count++;
                    if (*cp == '"') cp++;
                }
            }
        }

        if (e->package[0]) {
            ork_log(LOG_INFO, "policy: loaded entry: %s su=%d sudo=%d cmds=%d",
                    e->package, e->su_policy, e->sudo_policy,
                    e->sudo_cmd_count);
            g_entry_count++;
        }

        free(entry_buf);
        p = entry_end + 1;
    }

    free(buf);
    ork_log(LOG_INFO, "policy: loaded %d entries from %s",
            g_entry_count, path);
    pthread_rwlock_unlock(&g_lock);
}

/* ─── Lookup helpers ─────────────────────────────────────────────── */
static const policy_entry_t *find_entry(const char *pkg, uid_t uid)
{
    for (int i = 0; i < g_entry_count; i++) {
        const policy_entry_t *e = &g_entries[i];
        if (e->package[0] && strcmp(e->package, pkg) == 0)
            return e;
        /* Fallback: match by uid if package string not available */
        if (!pkg || pkg[0] == '\0')
            if (e->uid == uid) return e;
    }
    return NULL;
}

/* ─── Public API ─────────────────────────────────────────────────── */
ork_policy_decision_t policy_check_su(const char *pkg, uid_t uid)
{
    pthread_rwlock_rdlock(&g_lock);
    const policy_entry_t *e = find_entry(pkg, uid);
    ork_policy_decision_t d = e ? (ork_policy_decision_t)e->su_policy
                                 : ORK_POLICY_PROMPT;
    pthread_rwlock_unlock(&g_lock);
    return d;
}

ork_policy_decision_t policy_check_sudo(const char *pkg, uid_t uid,
                                         const char *command)
{
    pthread_rwlock_rdlock(&g_lock);
    const policy_entry_t *e = find_entry(pkg, uid);

    if (!e) {
        pthread_rwlock_unlock(&g_lock);
        return ORK_POLICY_PROMPT;
    }

    ork_policy_decision_t base = (ork_policy_decision_t)e->sudo_policy;

    /*
     * If base is ALLOW but a sudo_cmds whitelist exists, verify the
     * command is in the list.  If the list is empty, any command is
     * allowed (equivalent to ALL in sudoers).
     */
    if (base == ORK_POLICY_ALLOW && e->sudo_cmd_count > 0) {
        bool found = false;
        for (int i = 0; i < e->sudo_cmd_count; i++) {
            /*
             * Match either the exact full command or the basename
             * of the command against the policy entry.
             */
            if (strcmp(command, e->sudo_cmds[i]) == 0) {
                found = true;
                break;
            }
            /* Check if command starts with allowed entry (path prefix) */
            size_t entry_len = strlen(e->sudo_cmds[i]);
            if (strncmp(command, e->sudo_cmds[i], entry_len) == 0 &&
                (command[entry_len] == ' ' || command[entry_len] == '\0')) {
                found = true;
                break;
            }
        }
        if (!found) base = ORK_POLICY_DENY;
    }

    pthread_rwlock_unlock(&g_lock);
    return base;
}

void policy_reload(void)
{
    ork_log(LOG_INFO, "policy: reloading from %s", ORK_POLICY_PATH);
    policy_load(ORK_POLICY_PATH);
}
