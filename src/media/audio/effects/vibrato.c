// SPDX-License-Identifier: Apache-2.0
#include "audio.h"
#include "effects.h"
#include <math.h>
#include <string.h>
static uint32_t vib_offset(uint32_t write_index, float delay, float *fraction) {
 float read_index = (float)write_index - 1.0f - delay;
 if(read_index < 0.0f) read_index += (float)ring_size;
 if(read_index >= (float)ring_size) read_index -= (float)ring_size;
 const uint32_t offset = (uint32_t)read_index;
 *fraction = read_index - (float)offset;
 return offset;
}
void vibrato_state_reset(vibrato_state *state) {
 memset(state->ring, 0, sizeof(state->ring));
 state->write_index = 0;
 state->phase = 0.0f;
}
void apply_vibrato(float *pcm, vibrato_state *state) {
 if(!state->enabled) return;
 const float pi = 3.14159265358979323846f;
 const float phase_limit = 2.0f * pi;
 const float phase_step = 2.0f * pi * state->frequency / (float)pcm_rate;
 const float depth = state->depth;
 float phase = state->phase;
 uint32_t write_index = state->write_index;
 for(size_t index = 0; index < mixed_samples; index += 2) {
  const float lfo_value = (float)((sin((double)phase) + 1.0) * 0.5);
  const float delay = lfo_value * depth * (float)(ring_size / 2U) + 3.0f;
  float fraction;
  const uint32_t offset = vib_offset(write_index, delay, &fraction);
  const f2 *ring = state->ring + offset, y0 = ring[0], y1 = ring[1], y2 = ring[2], y3 = ring[3];
  const f2 c1 = 0.5f * (y2 - y0);
  const f2 c2 = (y0 - 2.5f * y1) + (2.0f * y2 - 0.5f * y3);
  const f2 c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
  const f2 value = ((c3 * fraction + c2) * fraction + c1) * fraction + y1;
  memcpy(state->ring + write_index, pcm + index, sizeof(f2));
  if(write_index < 3) state->ring[ring_size + write_index] = state->ring[write_index];
  if(++write_index == ring_size) write_index = 0;
  phase += phase_step;
  while(phase > phase_limit) phase -= phase_limit;
  memcpy(pcm + index, &value, sizeof(value));
 }
 state->phase = phase;
 state->write_index = write_index;
}
