// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "sources.h"
#include <yyjson.h>
[[nodiscard]] yyjson_doc *yt_extract_page(sources_host *host, strview page, const char *marker);
