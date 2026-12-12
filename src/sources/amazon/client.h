// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../../media/fetch/results.h"
#include "fetch.h"
extern const char *const amazon_domains[13];
bool amazon_host_matches(strview host);
media_result amazon_load(strview identifier, cancel_check cancelled, void *context, results_builder **out, media_error_view *error);
media_result amazon_search(strview query, cancel_check cancelled, void *context, results_builder **out, media_error_view *error);
