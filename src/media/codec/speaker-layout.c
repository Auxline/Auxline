// SPDX-License-Identifier: Apache-2.0
#include "speaker-layout.h"
typedef struct downmix_matrix {
 float left[8];
 float right[8];
} downmix_matrix;
static constexpr downmix_matrix back_center = {{0.453082f, 0, 0.320377f, 0.226541f}, {0, 0.453082f, 0.320377f, 0.226541f}};
static constexpr downmix_matrix matrices[] = {
{{0.585786f, 0.414214f, 0.0f}, {0.0f, 0.414214f, 0.585786f}},
{{0.422650f, 0.0f, 0.366025f, 0.211325f}, {0.0f, 0.422650f, 0.211325f, 0.366025f}},
{{0.650802f, 0.460186f, 0.0f, 0.563611f, 0.325401f}, {0.0f, 0.460186f, 0.650802f, 0.325401f, 0.563611f}},
{{0.529067f, 0.374107f, 0.0f, 0.458186f, 0.264534f, 0.374107f}, {0.0f, 0.374107f, 0.529067f, 0.264534f, 0.458186f, 0.374107f}},
{{0.455310f, 0.321953f, 0.0f, 0.394310f, 0.227655f, 0.278819f, 0.321953f}, {0.0f, 0.321953f, 0.455310f, 0.227655f, 0.394310f, 0.278819f, 0.321953f}},
{{0.388631f, 0.274804f, 0.0f, 0.336565f, 0.194316f, 0.336565f, 0.194316f, 0.274804f}, {0.0f, 0.274804f, 0.388631f, 0.194316f, 0.336565f, 0.194316f, 0.336565f, 0.274804f}},
};
static inline void downmix(float *samples, const int16_t *pcm, size_t frames, uint32_t channels, const downmix_matrix *matrix) {
 for(size_t frame = 0; frame < frames; ++frame) {
  float left = 0.0f, right = 0.0f;
  for(uint32_t channel = 0; channel < channels; ++channel) {
   const size_t index = frame * channels + channel;
   const float value = pcm ? (float)pcm[index] : samples[index];
   left += value * matrix->left[channel];
   right += value * matrix->right[channel];
  }
  samples[2 * frame] = left;
  samples[2 * frame + 1] = right;
 }
}
void downmix_aac(float *samples, const int16_t *pcm, size_t frames, uint32_t channels) {
 downmix(samples, pcm, frames, channels, channels == 4 ? &back_center : &matrices[channels - 3]);
}
void compact_stereo(float *samples, size_t frames, uint32_t channels) { downmix(samples, nullptr, frames, channels, &matrices[channels - 3]); }
