// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "transport.h"
typedef struct migration migration;
bool migrate_route(migration **active, Service *service, const routerequest *request, ws_reply *reply, uint64_t now);
void migrate_tick(migration **active, Service *service, uint64_t now);
void migrate_stop(migration **active);
