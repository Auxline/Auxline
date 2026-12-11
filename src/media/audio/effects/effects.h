// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "audio.h"
static inline bool mix_identity(const stereomix *mix) {
 return mix->left_to_left == 1.0f && mix->left_to_right == 0.0f && mix->right_to_left == 0.0f && mix->right_to_right == 1.0f;
}
typedef struct rotation_state {
 double phase;
 float rotation_hz;
} rotation_state;
typedef struct tremolo_state {
 double phase;
 float frequency;
 float depth;
} tremolo_state;
static inline bool distortion_on(const media_distortion *d) {
 return d->sin_offset != 0.0f || d->sin_scale != 1.0f || d->cos_offset != 0.0f || d->cos_scale != 1.0f || d->tan_offset != 0.0f || d->tan_scale != 1.0f || d->offset != 0.0f ||
        d->scale != 1.0f;
}
static constexpr uint32_t ring_size = 192;
typedef struct vibrato_state {
 float left_buffer[(ring_size + 3U)];
 float right_buffer[(ring_size + 3U)];
 uint32_t write_index;
 float phase;
 float frequency;
 float depth;
 bool enabled;
} vibrato_state;
enum { reverb_line_count = 4 };
typedef struct reverb_hist {
 float buffer[1423 + 1877 + 2237 + 2591];
 size_t position[reverb_line_count];
 float filtered[reverb_line_count];
} reverb_hist;
typedef struct reverb_state {
 reverb_hist *history;
 float feedback[reverb_line_count];
 float mix;
 float decay;
 float damping;
} reverb_state;
static constexpr size_t eq_lanes = eq_bands + 1U;
typedef struct eq_channel {
 float input_history[2];
 float output_history[2][eq_lanes];
} eq_channel;
typedef struct eq_state {
 float gains[eq_bands];
 eq_channel channels[2];
 bool enabled;
} eq_state;
void equalizer_init(void);
void eq_reset(eq_state *state);
void eq_set_gains(eq_state *state, const float gains[eq_bands]);
void apply_rotation(float *pcm, rotation_state *state);
void apply_tremolo(float *pcm, tremolo_state *state);
void apply_distortion(float *pcm, const media_distortion *state);
void vibrato_state_reset(vibrato_state *state);
void apply_vibrato(float *pcm, vibrato_state *state);
void reverb_reset(reverb_state *state);
void reverb_set(reverb_state *state, float mix, float decay, float damping);
void apply_reverb(float *pcm, reverb_state *state);
void mix_stereo(const float *input, float *output, const stereomix *mix);
void apply_equalizer(float *pcm, eq_state *state);
