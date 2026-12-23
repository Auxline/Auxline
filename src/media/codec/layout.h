// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
void downmix(float *samples, size_t frames, uint32_t channels, bool aac);
