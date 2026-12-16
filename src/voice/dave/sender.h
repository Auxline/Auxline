// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
struct sender;
struct sender *sender_new(const uint8_t base[16]);
void sender_free(struct sender *s);
size_t sender_seal(struct sender *s, const uint8_t *in, size_t n, uint8_t *out);
