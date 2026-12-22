// SPDX-License-Identifier: Apache-2.0
#include "resampler.h"
#include "vec.h"
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
static_assert(resampler_taps % 4U == 0, "stereo resampler tap count must be divisible by four");
struct resamp {
 unsigned rate;
 size_t phase_count;
 size_t references;
 alignas(64) float weights[];
};
static resamp identity = {.rate = pcm_rate};
static atomic_flag phase_mutex = ATOMIC_FLAG_INIT;
static resamp *phase_live[16];
static void phase_lock(void) {
 while(atomic_flag_test_and_set_explicit(&phase_mutex, memory_order_acquire)) {}
}
static void phase_unlock(void) { atomic_flag_clear_explicit(&phase_mutex, memory_order_release); }
static resamp *drop_phases_locked(resamp *table) {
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
static resamp *phase_table(unsigned rate, resamp *created) {
 phase_lock();
 resamp **empty = nullptr;
 for(size_t index = 0; index < 16; ++index) {
  resamp *table = phase_live[index];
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
static_assert(414'720'000'000 + framesamples + resampler_radius < UINT64_MAX / 192'000);
mediastatus get_window(const resamp *resampler, uint64_t source_samples, uint64_t output_start, unsigned count, resampler_window *window) {
 if(output_start > 414'720'000'000) return invalid_media;
 const unsigned rate = resampler->rate;
 const uint64_t first_base = output_start * rate / pcm_rate;
 const uint64_t last_base = (output_start + count - 1U) * rate / pcm_rate;
 if(last_base >= source_samples) return invalid_media;
 if(rate == pcm_rate) {
  *window = (resampler_window){.first = first_base, .last = last_base};
 } else {
  const uint64_t padded_last = last_base + resampler_radius;
  *window = (resampler_window){.first = first_base > resampler_radius - 1 ? first_base - resampler_radius + 1 : 0,
                               .last = source_samples - 1 < padded_last ? source_samples - 1 : padded_last};
 }
 return media_ok;
}
static unsigned tapslot(unsigned tap) { return (tap & ~6U) | (tap & 2U) << 1 | (tap & 4U) >> 1; }
static void generate_phases(resamp *table) {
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
   const double weight = window * sinc;
   phases[phase * resampler_taps + tapslot(tap)] = (float)weight;
   sum += weight;
  }
  for(unsigned tap = 0; tap < resampler_taps; ++tap) {
   float *weight = &phases[phase * resampler_taps + tap];
   *weight = (float)((double)*weight / sum);
  }
 }
}
static resamp *new_phase_table(unsigned rate) {
 size_t phase_count = pcm_rate / common_divisor(rate);
 if(phase_count > 1024) phase_count = 1024;
 resamp *table = aligned_alloc(64, sizeof(*table) + phase_count * resampler_taps * sizeof(float));
 if(table) {
  table->rate = rate;
  table->phase_count = phase_count;
  generate_phases(table);
 }
 return table;
}
mediastatus resampler_create(unsigned rate, resamp **output) {
 *output = nullptr;
 if(rate < 7350 || rate > 192'000) return no_source;
 if(rate == pcm_rate) {
  *output = &identity;
  return media_ok;
 }
 resamp *table = phase_table(rate, nullptr);
 if(!table) {
  resamp *created = new_phase_table(rate);
  if(!created) return media_oom;
  table = phase_table(rate, created);
  if(table != created) free(created);
 }
 *output = table;
 return media_ok;
}
void resampler_free(resamp *resampler) {
 if(!resampler || resampler == &identity) return;
 phase_lock();
 resamp *garbage = drop_phases_locked(resampler);
 phase_unlock();
 free(garbage);
}
static constexpr float normalize = 1.0f / 32768.0f;
static void render4(const float *const inputs[4], const float *const phases[4], unsigned channels, float *output) {
 f8 sums[4] = {};
 for(unsigned tap = 0; tap < resampler_taps; tap += 8) {
  for(unsigned lane = 0; lane < 4; ++lane) {
   const f8 taps = load8(phases[lane] + tap), first = load8(inputs[lane] + channels * tap);
   const f8 low = channels == 2 ? first : __builtin_shufflevector(first, first, 0, 0, 1, 1, 2, 2, 3, 3);
   const f8 high = channels == 2 ? load8(inputs[lane] + 2U * tap + 8U) : __builtin_shufflevector(first, first, 4, 4, 5, 5, 6, 6, 7, 7);
   sums[lane] += low * __builtin_shufflevector(taps, taps, 0, 0, 1, 1, 4, 4, 5, 5);
   sums[lane] += high * __builtin_shufflevector(taps, taps, 2, 2, 3, 3, 6, 6, 7, 7);
  }
 }
 turn2(sums);
 const f8 mixed = (sums[0] + sums[1] + (sums[2] + sums[3])) * normalize;
 if(channels == 2) store8(output, mixed);
 else
  for(unsigned lane = 0; lane < 4; ++lane) output[lane] = mixed[2U * lane];
}
void resampler_render(const resamp *resampler, const float *samples, resampler_window range, uint64_t source_samples, unsigned channels, uint64_t output_start, unsigned count,
                      float *output) {
 const unsigned rate = resampler->rate;
 if(rate == pcm_rate) {
  for(size_t index = 0; index < (size_t)count * channels; ++index) output[index] = samples[index] * normalize;
  return;
 }
 const size_t phase_count = resampler->phase_count;
 const uint64_t position = output_start * rate;
 int64_t base = (int64_t)(position / pcm_rate);
 unsigned remainder = (unsigned)(position % pcm_rate);
 const unsigned step = rate / pcm_rate;
 const unsigned fraction = rate % pcm_rate;
 for(unsigned frame = 0; frame < count; frame += 4) {
  int64_t starts[4];
  const float *phases[4];
  for(unsigned lane = 0; lane < 4; ++lane) {
   starts[lane] = base - resampler_radius + 1;
   phases[lane] = resampler->weights + remainder * phase_count / pcm_rate * resampler_taps;
   base += step;
   remainder += fraction;
   if(remainder >= pcm_rate) {
    remainder -= pcm_rate;
    ++base;
   }
  }
  if(count - frame >= 4 && starts[0] >= 0 && (uint64_t)starts[3] + resampler_taps <= source_samples) {
   const float *inputs[4];
   for(unsigned lane = 0; lane < 4; ++lane) inputs[lane] = samples + (size_t)((uint64_t)starts[lane] - range.first) * channels;
   render4(inputs, phases, channels, output + (size_t)frame * channels);
   continue;
  }
  for(unsigned lane = 0; lane < 4 && frame + lane < count; ++lane) {
   float *frame_output = output + (size_t)(frame + lane) * channels;
   if(starts[lane] >= 0 && (uint64_t)starts[lane] + resampler_taps <= source_samples) {
    const float *input = samples + (size_t)((uint64_t)starts[lane] - range.first) * channels;
    const float *const inputs[4] = {input, input, input, input};
    const float *const weights[4] = {phases[lane], phases[lane], phases[lane], phases[lane]};
    float rendered[8];
    render4(inputs, weights, channels, rendered);
    for(unsigned channel = 0; channel < channels; ++channel) frame_output[channel] = rendered[channel];
    continue;
   }
   float left = 0.0f;
   float right = 0.0f;
   for(unsigned tap = 0; tap < resampler_taps; ++tap) {
    int64_t absolute = starts[lane] + tap;
    if(absolute < 0) absolute = 0;
    else if((uint64_t)absolute >= source_samples) absolute = (int64_t)(source_samples - 1);
    const size_t index = (size_t)((uint64_t)absolute - range.first) * channels;
    left += samples[index] * phases[lane][tapslot(tap)];
    if(channels == 2) right += samples[index + 1] * phases[lane][tapslot(tap)];
   }
   frame_output[0] = left * normalize;
   if(channels == 2) frame_output[1] = right * normalize;
  }
 }
}
