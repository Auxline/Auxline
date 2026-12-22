// SPDX-License-Identifier: Apache-2.0
#include "effects.h"
#include "audio.h"
#include "../pcm.h"
#include <math.h>
#include <string.h>
#include <threads.h>
static f8 ka[4], kb[4], kg[4];
static once_flag coeffs_once = ONCE_FLAG_INIT;
static void setband(size_t band, double center) {
 const double edge_gain = 0.5;
 const double center_angle = 2.0 * 3.14159265358979323846 * center / pcm_rate;
 const double edge_angle = 2.0 * 3.14159265358979323846 * center / sqrt(pow(2.0, 2.0 / 3.0)) / pcm_rate;
 const double center_cos = cos(center_angle);
 const double edge_cos = cos(edge_angle);
 const double edge_sin = sin(edge_angle);
 const double shared = edge_gain * center_cos * center_cos - 2.0 * edge_gain * edge_cos * center_cos + edge_gain;
 const double a = shared - edge_sin * edge_sin;
 const double b = 2.0 * edge_gain * edge_cos * edge_cos + edge_gain * center_cos * center_cos - 2.0 * edge_gain * edge_cos * center_cos - edge_gain + edge_sin * edge_sin;
 const double c = 0.25 * shared - 0.25 * edge_sin * edge_sin;
 const double vertex = -b / (2.0 * a);
 const double spread = sqrt(-(c - b * b / (4.0 * a)) / a);
 const double root = fmin(vertex - spread, vertex + spread);
 for(size_t lane = 2 * band % 8; lane < 2 * band % 8 + 2; lane++) {
  ka[band / 4][lane] = (float)(0.5 - root);
  kb[band / 4][lane] = (float)(2.0 * root);
  kg[band / 4][lane] = (float)(2.0 * (0.5 + root) * center_cos);
 }
}
static void compute_coeffs(void) {
 static const double centers[eq_bands] = {25.0, 40.0, 63.0, 100.0, 160.0, 250.0, 400.0, 630.0, 1000.0, 1600.0, 2500.0, 4000.0, 6300.0, 10000.0, 16000.0};
 for(size_t band = 0; band < eq_bands; ++band) setband(band, centers[band]);
}
void equalizer_init(void) { call_once(&coeffs_once, compute_coeffs); }
void eq_reset(eq_state *state) {
 memset(state->input_history, 0, sizeof(state->input_history));
 memset(state->output_history, 0, sizeof(state->output_history));
}
void eq_set_gains(eq_state *state, const float gains[eq_bands]) {
 const bool was_enabled = state->enabled;
 memcpy(state->gains, gains, sizeof(state->gains));
 state->enabled = false;
 for(size_t band = 0; band < eq_bands; ++band) {
  if(state->gains[band] != 0.0f) {
   state->enabled = true;
   break;
  }
 }
 if(was_enabled != state->enabled) eq_reset(state);
}
[[gnu::always_inline]] static inline void eq_run(float *pcm, eq_state *state, const uint8_t *bands, size_t count) {
 f8 y1[4], y2[4];
 memcpy(y2, state->output_history[0], sizeof y2);
 memcpy(y1, state->output_history[1], sizeof y1);
 f2 x2, x1;
 memcpy(&x2, state->input_history[0], sizeof x2);
 memcpy(&x1, state->input_history[1], sizeof x1);
 for(size_t i = 0; i < framesamples * 2; i += 8) {
  f8 cols[eq_lanes];
  for(size_t j = 0; j < 4; j++) {
   f2 x;
   memcpy(&x, pcm + i + 2 * j, sizeof x);
   const f2 delta = x - x2;
   const f8 input_delta = __builtin_shufflevector(delta, delta, 0, 1, 0, 1, 0, 1, 0, 1);
   for(size_t k = 0; k < 4; k++) {
    cols[4 * k + j] = ka[k] * input_delta + kg[k] * y1[k] - kb[k] * y2[k];
    y2[k] = y1[k];
    y1[k] = cols[4 * k + j];
   }
   x2 = x1;
   x1 = x;
  }
  for(size_t k = 0; k < eq_lanes; k += 4) turn2(cols + k);
  f8 result = load8(pcm + i) * .25f;
  for(size_t n = 0; n < count; n++) result += cols[bands[n]] * state->gains[bands[n]];
  for(size_t j = 0; j < 8; j++) pcm[i + j] = pcm_clamp_unit(result[j] * 4.f);
 }
 memcpy(state->output_history[0], y2, sizeof y2);
 memcpy(state->output_history[1], y1, sizeof y1);
 memcpy(state->input_history[0], &x2, sizeof x2);
 memcpy(state->input_history[1], &x1, sizeof x1);
}
void apply_equalizer(float *pcm, eq_state *state) {
 static const uint8_t all[eq_bands] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14};
 if(!state->enabled) return;
 uint8_t active[eq_bands];
 size_t active_count = 0;
 for(size_t band = 0; band < eq_bands; ++band) {
  if(state->gains[band] != 0.0f) active[active_count++] = (uint8_t)band;
 }
 if(active_count < 8) eq_run(pcm, state, active, active_count);
 else eq_run(pcm, state, all, eq_bands);
}
