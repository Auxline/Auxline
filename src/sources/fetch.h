// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media/media.h"
#include "webcurl.h"
typedef bool (*cancelcheck)(void *context);
typedef struct htmlpart { const char *open, *close; } htmlpart;
typedef struct fetchreq {
 strview url, agent, body;
 const strview *headers;
 size_t headercount;
 uint64_t net;
 bool v6;
 uint32_t timeout_ms;
 cancelcheck stop;
 void *stoparg;
 const char *want;
 char *got;
 size_t gotmax;
 const htmlpart *htmlparts;
 size_t htmlcount;
} fetchreq;
bool urlencode(char *output, size_t cap, size_t *length, strview input);
mediastatus grab(const fetchreq *request, httpreply **body, long *httpstatus, const char **why);
