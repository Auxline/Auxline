// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
static constexpr size_t session_id_len = 32;
bool session_id_valid(const char *input, size_t input_size);
bool new_session_id(char *output);
