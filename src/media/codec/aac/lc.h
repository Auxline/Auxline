// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
static constexpr uint32_t aacframe = 1024, aacchmax = 6;
extern const uint32_t aacrates[13];
typedef struct aacdecoder aacdecoder;
[[nodiscard]] aacdecoder *aacnew(uint32_t rateindex, uint32_t channels);
bool aacdecode(aacdecoder *d, const uint8_t *data, size_t size, float *pcm);
