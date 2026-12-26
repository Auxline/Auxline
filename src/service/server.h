// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "text.h"
struct Service;
typedef struct wsserver wsserver;
typedef struct wsreply wsreply;
typedef struct wsreq {
 strview method, path, query;
 struct httpreply *body;
 const struct webhead *head;
 bool known;
} wsreq;
void replysend(wsreply *reply, unsigned status, const char *mime, strview body);
void replyquit(wsreply *reply, void (*abort)(void *data), void *data);
void wssend(wsserver *s, uint64_t id, strview text);
void wswake(wsserver *s);
[[nodiscard]] wsserver *servnew(const char *host, unsigned port, const char *password, struct Service *service);
void servrun(wsserver *s);
void servstop(wsserver *s);
void servfree(wsserver *s);
static inline const char *reasonof(unsigned int status) {
 switch(status) {
 case 200: return "OK";
 case 204: return "No Content";
 case 400: return "Bad Request";
 case 401: return "Unauthorized";
 case 404: return "Not Found";
 case 409: return "Conflict";
 case 502: return "Bad Gateway";
 case 503: return "Service Unavailable";
 default: return "";
 }
}
