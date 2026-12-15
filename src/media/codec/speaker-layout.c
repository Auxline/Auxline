// SPDX-License-Identifier: Apache-2.0
#include "speaker-layout.h"
typedef struct downmix_matrix {
 float left[8];
 float right[8];
} downmix_matrix;
static constexpr uint32_t channel_maps[8][8] = {
{0}, {0, 1}, {0, 2, 1}, {0, 1, 2, 3}, {0, 2, 1, 3, 4}, {0, 2, 1, 4, 5, 3}, {0, 2, 1, 5, 6, 4, 3}, {0, 2, 1, 6, 7, 4, 5, 3},
};
static bool set_layout(speaker_layout *layout, uint32_t channels, const uint32_t *mapping) {
 if(!channels || channels > 8) return false;
 *layout = (speaker_layout){.channels = channels};
 for(uint32_t channel = 0; channel < channels; ++channel) layout->canonical_from_src[channel] = mapping[channel];
 return true;
}
bool wave_layout(uint32_t channels, uint32_t mask, speaker_layout *layout) {
 switch(mask) {
 case 0x0004: return channels == 1 ? set_layout(layout, channels, channel_maps[0]) : false;
 case 0x0003: return channels == 2 ? set_layout(layout, channels, channel_maps[1]) : false;
 case 0x0007: return channels == 3 ? set_layout(layout, channels, channel_maps[2]) : false;
 case 0x0107:
  if(channels != 4 || !set_layout(layout, channels, channel_maps[3])) return false;
  layout->back_center = true;
  return true;
 case 0x0033: return channels == 4 ? set_layout(layout, channels, channel_maps[3]) : false;
 case 0x0037:
 case 0x0607: return channels == 5 ? set_layout(layout, channels, channel_maps[4]) : false;
 case 0x003f:
 case 0x060f: return channels == 6 ? set_layout(layout, channels, channel_maps[5]) : false;
 case 0x070f: return channels == 7 ? set_layout(layout, channels, channel_maps[6]) : false;
 case 0x063f: return channels == 8 ? set_layout(layout, channels, channel_maps[7]) : false;
 default: return false;
 }
}
static bool vorbis_layout(uint32_t channels, speaker_layout *layout) {
 if(channels < 3 || channels > 8) return false;
 *layout = (speaker_layout){.channels = channels};
 for(uint32_t channel = 0; channel < channels; ++channel) layout->canonical_from_src[channel] = channel;
 return true;
}
bool downmix_stereo(const speaker_layout *layout, const float *source, size_t source_count, float *left, float *right) {
 if(layout->channels < 3 || layout->channels > 8 || source_count < layout->channels) return false;
 const downmix_matrix *matrix =
 layout->back_center
 ? &(const downmix_matrix){{0.453082f, 0, 0.320377f, 0.226541f}, {0, 0.453082f, 0.320377f, 0.226541f}}
 : &(const downmix_matrix[]){
   {{0.585786f, 0.414214f, 0.0f}, {0.0f, 0.414214f, 0.585786f}},
   {{0.422650f, 0.0f, 0.366025f, 0.211325f}, {0.0f, 0.422650f, 0.211325f, 0.366025f}},
   {{0.650802f, 0.460186f, 0.0f, 0.563611f, 0.325401f}, {0.0f, 0.460186f, 0.650802f, 0.325401f, 0.563611f}},
   {{0.529067f, 0.374107f, 0.0f, 0.458186f, 0.264534f, 0.374107f}, {0.0f, 0.374107f, 0.529067f, 0.264534f, 0.458186f, 0.374107f}},
   {{0.455310f, 0.321953f, 0.0f, 0.394310f, 0.227655f, 0.278819f, 0.321953f}, {0.0f, 0.321953f, 0.455310f, 0.227655f, 0.394310f, 0.278819f, 0.321953f}},
   {{0.388631f, 0.274804f, 0.0f, 0.336565f, 0.194316f, 0.336565f, 0.194316f, 0.274804f}, {0.0f, 0.274804f, 0.388631f, 0.194316f, 0.336565f, 0.194316f, 0.336565f, 0.274804f}},
   }[layout->channels - 3];
 float output_left = 0.0f;
 float output_right = 0.0f;
 for(uint32_t channel = 0; channel < layout->channels; ++channel) {
  const uint32_t index = layout->canonical_from_src[channel];
  if(index >= layout->channels) return false;
  output_left += source[index] * matrix->left[channel];
  output_right += source[index] * matrix->right[channel];
 }
 *left = output_left;
 *right = output_right;
 return true;
}
bool compact_stereo(float *samples, size_t sample_count, size_t frames, uint32_t channels) {
 if(channels < 1 || channels > 8 || frames > sample_count / channels || frames > sample_count / 2) return false;
 if(channels == 1) {
  for(size_t frame = frames; frame > 0; --frame) {
   const float sample = samples[frame - 1];
   samples[2 * (frame - 1)] = sample;
   samples[2 * (frame - 1) + 1] = sample;
  }
  return true;
 }
 if(channels == 2) return true;
 speaker_layout layout;
 if(!vorbis_layout(channels, &layout)) return false;
 for(size_t frame = 0; frame < frames; ++frame) {
  float left = 0.0f;
  float right = 0.0f;
  if(!downmix_stereo(&layout, samples + frame * channels, channels, &left, &right)) return false;
  samples[2 * frame] = left;
  samples[2 * frame + 1] = right;
 }
 return true;
}
