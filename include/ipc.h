/*
 * OpenRootKit - include/ipc.h
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#pragma once

#include "ork.h"
#include <sys/types.h>

int     ork_ipc_connect(void);
int     ork_ipc_listen(void);
int     ork_ipc_send_msg(int fd, ork_req_type_t type,
                         const void *payload, uint16_t payload_len);
int     ork_ipc_recv_hdr(int fd, ork_msg_hdr_t *hdr);

ssize_t ork_write_full(int fd, const void *buf, size_t len);
ssize_t ork_read_full(int fd, void *buf, size_t len);
