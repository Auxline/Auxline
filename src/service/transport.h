// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include "../ws/server.h"
#include "service.h"
typedef struct ServiceAdapter ServiceAdapter;
[[nodiscard]] ServiceAdapter *adapter_create(void);
void bind_service(ServiceAdapter *adapter, Service *service);
void bind_server(ServiceAdapter *adapter, ws_server *server);
bool start_catalog(ServiceAdapter *adapter, const config *config);
void stop_catalog(ServiceAdapter *adapter);
bool free_catalog(ServiceAdapter *adapter);
ws_callbacks adapter_cbs(void);
bool adapter_send(void *context, uint64_t connection, const char *data, size_t size);
void adapter_tick(void *user_data);
