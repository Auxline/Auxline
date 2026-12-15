// SPDX-License-Identifier: Apache-2.0
#include "resampler.h"
#include <math.h>
#include <stdatomic.h>
#include <stdckdint.h>
#include <stdlib.h>
static_assert(resampler_taps % 4U == 0, "stereo resampler tap count must be divisible by four");
struct MediaResampler {
 unsigned rate;
 size_t phase_count;
 size_t references;
 float weights[];
};
static_assert(1024 <= (SIZE_MAX - sizeof(MediaResampler)) / resampler_taps / sizeof(float));
static MediaResampler identity = {.rate = pcm_rate};
static atomic_flag phase_mutex = ATOMIC_FLAG_INIT;
static MediaResampler *phase_live[16];
static void phase_lock(void) {
 while(atomic_flag_test_and_set_explicit(&phase_mutex, memory_order_acquire)) {}
}
static void phase_unlock(void) { atomic_flag_clear_explicit(&phase_mutex, memory_order_release); }
static MediaResampler *drop_phases_locked(MediaResampler *table) {
 --table->references;
 if(table->references) return nullptr;
 for(size_t index = 0; index < 16; ++index) {
  if(phase_live[index] == table) {
   phase_live[index] = nullptr;
   break;
  }
 }
 return table;
}
static MediaResampler *phase_table(unsigned rate, MediaResampler *created) {
 phase_lock();
 MediaResampler **empty = nullptr;
 for(size_t index = 0; index < 16; ++index) {
  MediaResampler *table = phase_live[index];
  if(table && table->rate == rate) {
   ++table->references;
   phase_unlock();
   return table;
  }
  if(created && !empty && !table) empty = &phase_live[index];
 }
 if(created) {
  created->references = 1;
  if(empty) *empty = created;
 }
 phase_unlock();
 return created;
}
static unsigned common_divisor(unsigned left) {
 unsigned right = pcm_rate;
 while(right) {
  const unsigned remainder = left % right;
  left = right;
  right = remainder;
 }
 return left;
}
static bool supported_rate(unsigned rate) { return rate >= 7350 && rate <= 192'000; }
static mediastatus window_for_rate(unsigned rate, uint64_t source_samples, uint64_t output_start, unsigned count, resampler_window *window) {
 uint64_t last_output = 0;
 uint64_t first_position = 0;
 uint64_t last_position = 0;
 if(!supported_rate(rate) || !source_samples || !count || count > framesamples || output_start > 414'720'000'000) return invalid_media;
 if(ckd_add(&last_output, output_start, (uint64_t)count - 1U) || ckd_mul(&first_position, output_start, (uint64_t)rate) || ckd_mul(&last_position, last_output, (uint64_t)rate))
  return invalid_media;
 const uint64_t first_base = first_position / pcm_rate;
 const uint64_t last_base = last_position / pcm_rate;
 if(rate == pcm_rate) {
  if(last_base >= source_samples) return media_busy;
  window->first = first_base;
  window->last = last_base;
  return media_ok;
 }
 const uint64_t first = first_base > resampler_radius - 1 ? first_base - resampler_radius + 1 : 0;
 uint64_t padded_last = 0;
 if(ckd_add(&padded_last, last_base, (uint64_t)resampler_radius)) return invalid_media;
 const uint64_t last = source_samples - 1 < padded_last ? source_samples - 1 : padded_last;
 if(first > last || last_base >= source_samples) return media_busy;
 window->first = first;
 window->last = last;
 return media_ok;
}
static void generate_phases(MediaResampler *table) {
 const size_t phase_count = table->phase_count;
 float *phases = table->weights;
 const double pi = 3.14159265358979323846264338327950288;
 const double cutoff = 0.94 * fmin(1.0, (double)pcm_rate / table->rate);
 for(size_t phase = 0; phase < phase_count; ++phase) {
  const double fraction = (double)phase / (double)phase_count;
  double sum = 0.0;
  const double radius = (double)resampler_radius;
  for(unsigned tap = 0; tap < resampler_taps; ++tap) {
   const double distance = (double)((int)tap - resampler_radius + 1) - fraction;
   const double angle = pi * distance;
   const double window = 0.42 + 0.5 * cos(angle / radius) + 0.08 * cos(2.0 * angle / radius);
   const double sinc = fabs(distance) < 1e-12 ? cutoff : sin(angle * cutoff) / angle;
   const double weight = fabs(distance) <= radius ? window * sinc : 0.0;
   phases[phase * resampler_taps + tap] = (float)weight;
   sum += weight;
  }
  for(unsigned tap = 0; tap < resampler_taps; ++tap) {
   float *weight = &phases[phase * resampler_taps + tap];
   *weight = (float)(*weight / sum);
  }
 }
}
static MediaResampler *new_phase_table(unsigned rate) {
 size_t phase_count = pcm_rate / common_divisor(rate);
 if(phase_count > 1024) phase_count = 1024;
 MediaResampler *table = malloc(sizeof(*table) + phase_count * resampler_taps * sizeof(float));
 if(table) {
  table->rate = rate;
  table->phase_count = phase_count;
  generate_phases(table);
 }
 return table;
}
mediastatus resampler_create(unsigned rate, MediaResampler **output) {
 *output = nullptr;
 if(!supported_rate(rate)) return no_source;
 if(rate == pcm_rate) {
  *output = &identity;
  return media_ok;
 }
 MediaResampler *table = phase_table(rate, nullptr);
 if(!table) {
  MediaResampler *created = new_phase_table(rate);
  if(!created) return media_oom;
  table = phase_table(rate, created);
  if(table != created) free(created);
 }
 *output = table;
 return media_ok;
}
void resampler_free(MediaResampler *resampler) {
 if(!resampler || resampler == &identity) return;
 phase_lock();
 MediaResampler *garbage = drop_phases_locked(resampler);
 phase_unlock();
 free(garbage);
}
mediastatus get_window(const MediaResampler *resampler, uint64_t source_samples, uint64_t output_start, unsigned count, resampler_window *window) {
 return window_for_rate(resampler->rate, source_samples, output_start, count, window);
}
bool resampler_render(const MediaResampler *resampler, const float *samples, size_t sample_count, resampler_window range, uint64_t source_samples, unsigned channels,
                      uint64_t output_start, unsigned count, float *output, size_t output_count) {
 if(channels != 1 && channels != 2) return false;
 const unsigned rate = resampler->rate;
 resampler_window required = {};
 if(window_for_rate(rate, source_samples, output_start, count, &required) != media_ok || range.first != required.first || range.last != required.last) return false;
 if(sample_count != (range.last - range.first + 1) * channels || output_count != (size_t)count * channels) return false;
 const float normalize = 1.0f / 32768.0f;
 if(rate == pcm_rate) {
  for(size_t index = 0; index < output_count; ++index) output[index] = samples[index] * normalize;
  return true;
 }
 const size_t phase_count = resampler->phase_count;
 if(!phase_count) return false;
 const uint64_t position = output_start * rate;
 int64_t base = (int64_t)(position / pcm_rate);
 unsigned remainder = (unsigned)(position % pcm_rate);
 const unsigned step = rate / pcm_rate;
 const unsigned fraction = rate % pcm_rate;
 const uint64_t phase_numerator = (uint64_t)remainder * (uint64_t)phase_count;
 size_t phase = (size_t)(phase_numerator / pcm_rate);
 uint64_t phase_fraction = phase_numerator % pcm_rate;
 const uint64_t phase_step_num = (uint64_t)fraction * (uint64_t)phase_count;
 const size_t phase_step = (size_t)(phase_step_num / pcm_rate);
 const uint64_t phase_frac_step = phase_step_num % pcm_rate;
 for(unsigned frame = 0; frame < count; ++frame) {
  const float *weights = resampler->weights + phase * resampler_taps;
  const int64_t start = base - resampler_radius + 1;
  float left = 0.0f;
  float right = 0.0f;
  if(start >= 0 && (uint64_t)(base + resampler_radius) < source_samples) {
   const float *input = samples + (size_t)((uint64_t)start - range.first) * channels;
   if(channels == 1) {
    float left0 = 0.0f;
    float left1 = 0.0f;
    float left2 = 0.0f;
    float left3 = 0.0f;
    for(unsigned tap = 0; tap < resampler_taps; tap += 4) {
     left0 += input[tap] * weights[tap];
     left1 += input[tap + 1U] * weights[tap + 1U];
     left2 += input[tap + 2U] * weights[tap + 2U];
     left3 += input[tap + 3U] * weights[tap + 3U];
    }
    left = (left0 + left1) + (left2 + left3);
   } else {
    typedef float MediaStereoTaps [[gnu::vector_size(32), gnu::aligned(4)]];
    typedef float MediaMonoTaps [[gnu::vector_size(16), gnu::aligned(4)]];
    MediaStereoTaps sums = {};
    for(unsigned tap = 0; tap < resampler_taps; tap += 4) {
     const MediaMonoTaps taps = *(const MediaMonoTaps *)(weights + tap);
     sums += *(const MediaStereoTaps *)(input + 2U * tap) * __builtin_shufflevector(taps, taps, 0, 0, 1, 1, 2, 2, 3, 3);
    }
    left = (sums[0] + sums[2]) + (sums[4] + sums[6]);
    right = (sums[1] + sums[3]) + (sums[5] + sums[7]);
   }
  } else {
   for(unsigned tap = 0; tap < resampler_taps; ++tap) {
    int64_t absolute = start + tap;
    if(absolute < 0) absolute = 0;
    else if((uint64_t)absolute >= source_samples) absolute = (int64_t)(source_samples - 1);
    const size_t index = (size_t)((uint64_t)absolute - range.first) * channels;
    left += samples[index] * weights[tap];
    if(channels == 2) right += samples[index + 1] * weights[tap];
   }
  }
  output[(size_t)frame * channels] = left * normalize;
  if(channels == 2) output[(size_t)frame * 2 + 1] = right * normalize;
  base += step;
  remainder += fraction;
  if(remainder >= pcm_rate) {
   remainder -= pcm_rate;
   ++base;
  }
  phase += phase_step;
  phase_fraction += phase_frac_step;
  if(phase_fraction >= pcm_rate) {
   phase_fraction -= pcm_rate;
   ++phase;
  }
  if(phase >= phase_count) phase -= phase_count;
 }
 return true;
}
