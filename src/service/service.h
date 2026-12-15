// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "clock.h"
#include <stddef.h>
#include <stdint.h>
#include "../media/media.h"
#include "../config/config.h"
#include "../protocol/responses.h"
#include "../session/registry.h"
#include "../stats/process.h"
typedef struct Service Service;
typedef struct routerequest {
 strview method;
 strview path;
 strview query;
 strview authorization;
 const char *body;
 size_t body_size;
} routerequest;
typedef struct route_reply {
 int status;
 const char *content_type;
 jsonreply body;
} route_reply;
typedef bool (*send_fn)(void *context, void *connection, const char *data, size_t size);
typedef void (*wake_fn)(void *context);
typedef enum service_rc { service_ok = 0, svc_invalid, svc_rejected, service_oom, svc_send_failed } service_rc;
[[nodiscard]] Service *service_create(const config *config, Registry *registry, StatsCollector *stats, send_fn send, void *send_context);
void set_wake(Service *service, wake_fn wake, void *wake_context);
bool service_free(Service *service);
bool authorize(const Service *service, strview authorization);
bool service_http(Service *service, const routerequest *request, route_reply *response);
void http_reply_free(route_reply *response);
service_rc service_ws_open(Service *service, void *connection, bool v1, strview user_id, strview client_name, strview wanted_session_id, uint64_t now_ms, char *session_id_out);
bool service_ws_close(Service *service, void *connection, strview session_id, uint64_t now_ms);
bool session_up(const Service *service, strview session_id);
bool send_to_session(Service *service, strview session_id, const char *data, size_t size);
void service_tick(Service *service, uint64_t now_ms);
