// SPDX-License-Identifier: Apache-2.0
#include "timescale.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
static constexpr size_t timescale_seq = 1440;
static constexpr size_t ts_overlap = 240;
static constexpr size_t timescale_seek = 360;
static constexpr size_t ts_seek_step = 2;
static constexpr size_t ts_match_group = 12;
static constexpr size_t ts_step_out = timescale_seq - ts_overlap;
static constexpr size_t ts_out_cap = 4096;
struct MediaTimescale {
 float input[8192UL * 2];
 float output[ts_out_cap * 2];
 float tail[ts_overlap * 2];
 float window[4 * 2];
 size_t input_read;
 size_t input_frames;
 size_t output_read;
 size_t output_frames;
 size_t continuation;
 double resample_step;
 double tempo;
 double phase;
 double skip_error;
 bool has_tail;
 bool draining;
 bool primed;
};
MediaTimescale *ts_create(void) {
 MediaTimescale *timescale = calloc(1, sizeof(*timescale));
 if(timescale) {
  timescale->resample_step = 1.0;
  timescale->tempo = 1.0;
 }
 return timescale;
}
void ts_configure(MediaTimescale *timescale, double resample_step, double tempo) {
 timescale->resample_step = resample_step;
 timescale->tempo = tempo;
}
void ts_reset(MediaTimescale *timescale) {
 memset(timescale->window, 0, sizeof(timescale->window));
 timescale->input_read = 0;
 timescale->input_frames = 0;
 timescale->output_read = 0;
 timescale->output_frames = 0;
 timescale->continuation = 0;
 timescale->phase = 0.0;
 timescale->skip_error = 0.0;
 timescale->has_tail = false;
 timescale->draining = false;
 timescale->primed = false;
}
static size_t input_space(const MediaTimescale *timescale) { return 8192UL - timescale->input_read - timescale->input_frames; }
static void compact(float *frames, size_t *read, size_t count) {
 if(!*read) return;
 memmove(frames, frames + *read * 2U, count * 2U * sizeof(float));
 *read = 0;
}
static bool input_room(MediaTimescale *timescale, size_t count) {
 if(input_space(timescale) >= count) return true;
 if(8192UL - timescale->input_frames < count) return false;
 compact(timescale->input, &timescale->input_read, timescale->input_frames);
 return true;
}
static float *output_add(MediaTimescale *timescale, size_t count) {
 if(ts_out_cap - timescale->output_read - timescale->output_frames < count) compact(timescale->output, &timescale->output_read, timescale->output_frames);
 float *output = timescale->output + (timescale->output_read + timescale->output_frames) * 2U;
 timescale->output_frames += count;
 return output;
}
static void output_append(MediaTimescale *timescale, const float *frames, size_t count) { memcpy(output_add(timescale, count), frames, count * 2U * sizeof(float)); }
static void input_consume(MediaTimescale *timescale, size_t count) {
 timescale->input_read += count;
 timescale->input_frames -= count;
 if(!timescale->input_frames) timescale->input_read = 0;
 timescale->continuation = timescale->continuation > count ? timescale->continuation - count : 0;
}
static size_t best_offset(const MediaTimescale *timescale) {
 float tail_mono[ts_overlap];
 static_assert(((size_t)(ts_overlap + ((timescale_seek - 1U) / ts_seek_step) * ts_seek_step)) % 2U == 0 && ts_overlap % 2U == 0);
 double candidate_mono[2][((size_t)(ts_overlap + ((timescale_seek - 1U) / ts_seek_step) * ts_seek_step)) / 2U];
 for(size_t frame = 0; frame < ts_overlap; ++frame) tail_mono[frame] = timescale->tail[frame * 2U] + timescale->tail[frame * 2U + 1U];
 const float *input = timescale->input + timescale->input_read * 2U;
 for(size_t pair = 0; pair < ((size_t)(ts_overlap + ((timescale_seek - 1U) / ts_seek_step) * ts_seek_step)) / 2U; ++pair) {
  const float *samples = input + pair * 4U;
  candidate_mono[0][pair] = (double)(samples[0] + samples[1]);
  candidate_mono[1][pair] = (double)(samples[2] + samples[3]);
 }
 size_t best = 0;
 double best_score = -HUGE_VAL;
 static_assert(timescale_seek % (ts_match_group * ts_seek_step) == 0);
 static_assert(ts_seek_step == 2);
 typedef double MediaMatchLanes [[gnu::vector_size(32)]];
 static_assert(ts_match_group % 4U == 0);
 for(size_t offset = 0; offset < timescale_seek; offset += ts_match_group * ts_seek_step) {
  MediaMatchLanes correlation[ts_match_group / 4U] = {};
  MediaMatchLanes energy[ts_match_group / 4U];
  for(size_t vector = 0; vector < ts_match_group / 4U; ++vector) energy[vector] = (MediaMatchLanes){1e-9, 1e-9, 1e-9, 1e-9};
  for(size_t frame = 0; frame < ts_overlap; frame += 2) {
   const size_t start = (offset + frame) / 2U;
   const double even_tail = (double)tail_mono[frame], odd_tail = (double)tail_mono[frame + 1U];
   for(size_t vector = 0; vector < ts_match_group / 4U; ++vector) {
    const size_t lane = start + vector * 4U;
    MediaMatchLanes even, odd;
    memcpy(&even, candidate_mono[0] + lane, sizeof(even));
    memcpy(&odd, candidate_mono[1] + lane, sizeof(odd));
    correlation[vector] += even * even_tail;
    correlation[vector] += odd * odd_tail;
    energy[vector] += even * even;
    energy[vector] += odd * odd;
   }
  }
  for(size_t lane = 0; lane < ts_match_group; ++lane) {
   const double score = correlation[lane / 4U][lane % 4U] / sqrt(energy[lane / 4U][lane % 4U]);
   if(score > best_score) {
    best_score = score;
    best = offset + lane * ts_seek_step;
   }
  }
 }
 return best;
}
static bool stretch_step(MediaTimescale *timescale) {
 const double skip = timescale->skip_error + (double)ts_step_out * timescale->tempo;
 const size_t consume = (size_t)skip;
 const size_t required = timescale_seq + timescale_seek > consume ? timescale_seq + timescale_seek : consume;
 if(timescale->input_frames < required) return false;
 if(ts_out_cap - timescale->output_frames < ts_step_out) return false;
 size_t offset = 0;
 const float *input = timescale->input + timescale->input_read * 2U;
 if(timescale->has_tail) {
  offset = best_offset(timescale);
  float *output = output_add(timescale, ts_step_out);
  const float *start = input + offset * 2U;
  for(size_t frame = 0; frame < ts_overlap; ++frame) {
   const float weight = (float)frame / (float)ts_overlap;
   for(size_t channel = 0; channel < 2; ++channel) {
    const size_t index = frame * 2 + channel;
    output[index] = timescale->tail[index] * (1.0f - weight) + start[index] * weight;
   }
  }
  memcpy(output + ts_overlap * 2U, start + ts_overlap * 2U, (ts_step_out - ts_overlap) * 2U * sizeof(float));
 } else {
  output_append(timescale, input, ts_step_out);
 }
 memcpy(timescale->tail, input + (offset + ts_step_out) * 2U, sizeof(timescale->tail));
 timescale->has_tail = true;
 timescale->continuation = offset + timescale_seq;
 timescale->skip_error = skip - (double)consume;
 input_consume(timescale, consume);
 return true;
}
static void drain_input(MediaTimescale *timescale) {
 if(timescale->has_tail) {
  if(ts_out_cap - timescale->output_frames < ts_overlap) return;
  output_append(timescale, timescale->tail, ts_overlap);
  input_consume(timescale, timescale->continuation < timescale->input_frames ? timescale->continuation : timescale->input_frames);
  timescale->has_tail = false;
 }
 const size_t space = ts_out_cap - timescale->output_frames;
 const size_t count = timescale->input_frames < space ? timescale->input_frames : space;
 output_append(timescale, timescale->input + timescale->input_read * 2U, count);
 input_consume(timescale, count);
}
static void process(MediaTimescale *timescale) {
 if(timescale->tempo == 1.0) {
  drain_input(timescale);
  return;
 }
 while(stretch_step(timescale)) {}
}
static size_t push_resample(MediaTimescale *timescale, const float *frames, size_t count) {
 size_t used = 0;
 while(used < count) {
  if(!input_room(timescale, 2)) break;
  const size_t space = input_space(timescale) - 1U;
  const size_t amount = count - used < space ? count - used : space;
  const size_t old_frames = amount < 2 ? amount : 2;
  const float *source = frames + used * 2U;
  float *destination = timescale->input + (timescale->input_read + timescale->input_frames) * 2U;
  memcpy(destination, timescale->window + 4U, old_frames * 2U * sizeof(float));
  if(amount > old_frames) memcpy(destination + old_frames * 2U, source, (amount - old_frames) * 2U * sizeof(float));
  const size_t recent = amount < 4 ? amount : 4;
  if(recent < 4) memmove(timescale->window, timescale->window + recent * 2U, (4U - recent) * 2U * sizeof(float));
  memcpy(timescale->window + (4U - recent) * 2U, source + (amount - recent) * 2U, recent * 2U * sizeof(float));
  timescale->input_frames += amount;
  used += amount;
 }
 process(timescale);
 return used;
}
size_t timescale_push(MediaTimescale *restrict timescale, const float *restrict frames, size_t count) {
 size_t used = 0;
 if(!timescale->primed && count) {
  for(size_t index = 0; index < 8; index += 2) {
   timescale->window[index] = frames[0];
   timescale->window[index + 1U] = frames[1];
  }
  timescale->primed = true;
 }
 double phase = timescale->phase;
 const double step = timescale->resample_step;
 if(step == 1.0 && phase == 0.0) return push_resample(timescale, frames, count);
 const size_t max_emit = (size_t)ceil(1.0 / step) + 1U;
 typedef float TsPair [[gnu::vector_size(8)]];
 TsPair window[4];
 memcpy(window, timescale->window, sizeof(window));
 while(used < count) {
  if(!input_room(timescale, max_emit)) break;
  window[0] = window[1];
  window[1] = window[2];
  window[2] = window[3];
  memcpy(&window[3], frames + used * 2, sizeof(window[3]));
  ++used;
  if(phase < 1.0) {
   const TsPair a = -0.5f * window[0] + 1.5f * window[1] - 1.5f * window[2] + 0.5f * window[3];
   const TsPair b = window[0] - 2.5f * window[1] + 2.0f * window[2] - 0.5f * window[3];
   const TsPair c = -0.5f * window[0] + 0.5f * window[2];
   float *destination = timescale->input + (timescale->input_read + timescale->input_frames) * 2U;
   size_t emitted = 0;
   do {
    const float t = (float)phase;
    const TsPair value = ((a * t + b) * t + c) * t + window[1];
    memcpy(destination + emitted * 2U, &value, sizeof(value));
    ++emitted;
    phase += step;
   } while(phase < 1.0);
   timescale->input_frames += emitted;
  }
  phase -= 1.0;
 }
 memcpy(timescale->window, window, sizeof(window));
 timescale->phase = phase;
 process(timescale);
 return used;
}
void ts_flush(MediaTimescale *timescale) {
 timescale->draining = true;
 compact(timescale->output, &timescale->output_read, timescale->output_frames);
 drain_input(timescale);
}
bool ts_drained(const MediaTimescale *timescale) { return timescale->draining && !timescale->has_tail && !timescale->input_frames && timescale->output_frames == 0; }
size_t timescale_pull(MediaTimescale *timescale, float *frames, size_t count) {
 const size_t available = timescale->output_frames < count ? timescale->output_frames : count;
 memcpy(frames, timescale->output + timescale->output_read * 2, available * 2 * sizeof(float));
 timescale->output_read += available;
 timescale->output_frames -= available;
 if(!timescale->output_frames) timescale->output_read = 0;
 if(!timescale->draining) process(timescale);
 return available;
}
