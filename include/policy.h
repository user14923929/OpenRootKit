/*
 * OpenRootKit - include/policy.h
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#pragma once

#include "ork.h"

void                  policy_load(const char *path);
void                  policy_reload(void);
ork_policy_decision_t policy_check_su(const char *pkg, uid_t uid);
ork_policy_decision_t policy_check_sudo(const char *pkg, uid_t uid,
                                         const char *command);
