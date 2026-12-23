// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media/media.h"
#include "writer.h"
#include <yyjson.h>
filterset filtersnone(void);
const char *readfilters(const yyjson_val *filters, unsigned allowed, filterset *out);
void addfilters(json *b, const filterset *v);
