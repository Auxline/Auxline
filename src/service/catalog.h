// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../config/config.h"
#include "../media/media.h"
#include "../ws/server.h"
typedef struct CatalogRuntime CatalogRuntime;
[[nodiscard]] CatalogRuntime *catalog_rt_create(const config *config, ws_server *server);
[[nodiscard]] media_catalog *catalog_catalog(CatalogRuntime *runtime);
[[nodiscard]] media_resolver *catalog_resolver(CatalogRuntime *runtime);
bool catalog_rt_stop(CatalogRuntime *runtime);
bool catalog_rt_free(CatalogRuntime *runtime);
void catalog_rt_load(CatalogRuntime *runtime, strview query, bool v1, ws_reply *response);
