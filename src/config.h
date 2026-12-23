// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "log.h"
typedef struct config {
 const char *host, *password, *sources, *clients, *token;
 unsigned port, searchlimit, listlimit, opusbitrate, filterramp, seekramp, pauseramp, filters;
 uint64_t net, nets;
 bool http, oauth, lyrics;
 loglevel level;
} config;
bool readconf(config *c, const char **error);
bool savetoken(const char *token);
