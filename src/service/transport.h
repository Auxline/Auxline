// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include "../ws/server.h"
#include "service.h"
typedef struct svcadapter svcadapter;
[[nodiscard]] svcadapter *adapter_create(void);
void bind_service(svcadapter *adapter, Service *service);
void bind_server(svcadapter *adapter, ws_server *server);
bool start_catalog(svcadapter *adapter, const config *config);
void stop_catalog(svcadapter *adapter);
bool free_catalog(svcadapter *adapter);
ws_callbacks adapter_cbs(void);
bool adapter_send(void *context, uint64_t connection, const char *data, size_t size);
void adapter_tick(void *user_data);
