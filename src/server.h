// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "text.h"
struct Service;
typedef struct wsserver wsserver;
typedef struct wsreply wsreply;
typedef struct wsreq {
 strview method, path, query, body;
 const struct webhead *head;
} wsreq;
void replysend(wsreply *reply, unsigned status, const char *mime, strview body);
void replyabort(wsreply *reply, void (*abort)(void *data), void *data);
void wssend(wsserver *s, uint64_t id, strview text);
void wswake(wsserver *s);
[[nodiscard]] wsserver *servernew(const char *host, unsigned port, struct Service *service);
void serverrun(wsserver *s);
void serverstop(wsserver *s);
void serverfree(wsserver *s);
