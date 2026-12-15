// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "media-io.h"
#include <stddef.h>
#include <stdint.h>
static constexpr uint32_t aac_frame_samples = 1024;
static constexpr uint32_t aac_ch_max = 6;
extern const uint32_t aac_sample_rates[13];
typedef struct MediaAacLc MediaAacLc;
typedef struct aac_lc_config {
 uint32_t rate_index;
 uint32_t sample_rate;
 uint32_t channel_config;
 uint32_t channels;
 uint32_t channel_mask;
} aac_lc_config;
mediastatus aac_lc_asc(const uint8_t *config, size_t config_size, aac_lc_config *parsed);
mediastatus aac_lc_fields(uint32_t aac_object, uint32_t rate_index, uint32_t channel_config, aac_lc_config *parsed);
[[nodiscard]] MediaAacLc *aac_lc_create(const aac_lc_config *config);
[[nodiscard]] const aac_lc_config *aac_lc_format(const MediaAacLc *decoder);
mediastatus aac_lc_decode(MediaAacLc *decoder, const uint8_t *payload, size_t payload_size, int16_t *pcm, size_t pcm_capacity);
