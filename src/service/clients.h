// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "service.h"
void clients_free(Service *service);
bool stats_reply(Service *service, route_reply *response, bool v1, bool event);
