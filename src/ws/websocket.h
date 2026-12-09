// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "connection-state.h"
ws_conn *ws_find_locked(struct ws_server *server, uint64_t id);
void ws_ws_remove(struct ws_server *server, ws_conn *connection);
void ws_ws_read(ws_conn *connection);
void ws_ws_pump(ws_conn *connection);
ws_conn *ws_ws_take(struct ws_server *server, uint64_t id);
void ws_process_send(struct ws_server *server, uint64_t id, ws_message *message);
void ws_req_close(ws_conn *connection, uint16_t close_code, const uint8_t *reason, size_t reason_length);
void ws_ws_tick(ws_conn *connection, int64_t now);
