// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "abi.h"
#include "audio.h"
bool opus_writer_encode(OpusEncoder *encoder, const float *pcm, unsigned char *output, size_t *written, int *opus_error);
