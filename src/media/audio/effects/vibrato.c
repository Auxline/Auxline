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
static float ring_read(const float *buffer, uint32_t offset, float fraction) {
 const float y0 = buffer[offset];
 const float y1 = buffer[offset + 1u];
 const float y2 = buffer[offset + 2u];
 const float y3 = buffer[offset + 3u];
 const float c1 = 0.5f * (y2 - y0);
 const float c2 = (y0 - 2.5f * y1) + (2.0f * y2 - 0.5f * y3);
 const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
 return ((c3 * fraction + c2) * fraction + c1) * fraction + y1;
}
static void ring_write(float *buffer, uint32_t write_index, float sample) {
 buffer[write_index] = sample;
 if(write_index < 3) buffer[ring_size + write_index] = sample;
}
void vibrato_state_reset(vibrato_state *state) {
 memset(state->buffer, 0, sizeof(state->buffer));
 state->write_index = 0;
 state->phase = 0.0f;
}
void apply_vibrato(float *pcm, vibrato_state *state) {
 if(!state->enabled) return;
 const float pi = 3.14159265358979323846f;
 const float phase_limit = 2.0f * pi;
 const float phase_step = 2.0f * pi * state->frequency / (float)pcm_rate;
 for(size_t index = 0; index < mixed_samples; index += 2) {
  const float lfo_value = (float)((sin((double)state->phase) + 1.0) * 0.5);
  const float delay = lfo_value * state->depth * (float)(ring_size / 2U) + 3.0f;
  float fraction;
  const uint32_t offset = vib_offset(state->write_index, delay, &fraction);
  for(size_t channel = 0; channel < pcm_channels; ++channel) {
   float *buffer = state->buffer[channel];
   const float output = ring_read(buffer, offset, fraction);
   ring_write(buffer, state->write_index, pcm[index + channel]);
   pcm[index + channel] = isfinite(output) ? output : 0.0f;
  }
  state->write_index++;
  if(state->write_index == ring_size) state->write_index = 0;
  state->phase += phase_step;
  while(state->phase > phase_limit) state->phase -= phase_limit;
 }
}
