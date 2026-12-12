// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../../media/media.h"
#include <stddef.h>
static constexpr size_t permalink_max = 1024;
bool sc_urn_valid(strview value);
bool norm_permalink(strview value, char *output, size_t output_capacity, size_t *output_length);
bool clean_sc_link(strview value, char *output, size_t output_capacity, size_t *output_length);
