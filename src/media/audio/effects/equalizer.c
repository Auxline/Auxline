// SPDX-License-Identifier: Apache-2.0
#include "effects.h"
#include "../../../audio.h"
#include "../pcm.h"
#include <math.h>
#include <string.h>
#include <threads.h>
typedef struct eq_coeffs {
 float beta;
 float alpha;
 float gamma;
} eq_coeffs;
static float alphas[eq_lanes];
static float betas[eq_lanes];
static float gammas[eq_lanes];
static once_flag coeffs_once = ONCE_FLAG_INIT;
static eq_coeffs band_coeffs(double center) {
 const double edge_gain = 0.5;
 const double center_angle = 2.0 * 3.14159265358979323846 * center / pcm_rate;
 const double edge_angle = 2.0 * 3.14159265358979323846 * center / sqrt(pow(2.0, (2.0 / 3.0))) / pcm_rate;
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
 return (eq_coeffs){
 .beta = (float)(2.0 * root),
 .alpha = (float)(0.5 - root),
 .gamma = (float)(2.0 * (0.5 + root) * center_cos),
 };
}
static void compute_coeffs(void) {
 for(size_t band = 0; band < eq_bands; ++band) {
  const eq_coeffs c = band_coeffs((const double[]){25.0, 40.0, 63.0, 100.0, 160.0, 250.0, 400.0, 630.0, 1000.0, 1600.0, 2500.0, 4000.0, 6300.0, 10000.0, 16000.0}[band]);
  alphas[band] = c.alpha;
  betas[band] = c.beta;
  gammas[band] = c.gamma;
 }
}
static void update_channel(eq_channel *state, float sample, size_t older) {
 const float input_delta = sample - state->input_history[older];
 const float *previous = state->output_history[!older];
 float *output = state->output_history[older];
 for(size_t band = 0; band < eq_lanes; ++band) {
  const float band_result = alphas[band] * input_delta + gammas[band] * previous[band] - betas[band] * output[band];
  output[band] = band_result;
 }
 state->input_history[older] = sample;
}
void equalizer_init(void) { call_once(&coeffs_once, compute_coeffs); }
void eq_reset(eq_state *state) { memset(state->channels, 0, sizeof(state->channels)); }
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
void apply_equalizer(float *pcm, eq_state *state) {
 if(!state->enabled) return;
 uint8_t active[eq_bands];
 size_t active_count = 0;
 for(size_t band = 0; band < eq_bands; ++band) {
  if(state->gains[band] != 0.0f) active[active_count++] = (uint8_t)band;
 }
 for(size_t i = 0; i < framesamples * 2; i += 4) {
  float result[4];
  for(size_t j = 0; j < 4; j++) {
   result[j] = pcm[i + j] * .25f;
   update_channel(&state->channels[j & 1], pcm[i + j], j >> 1);
  }
  if(active_count < 8) {
   for(size_t k = 0; k < active_count; k++) {
    for(size_t j = 0; j < 4; j++) result[j] += state->channels[j & 1].output_history[j >> 1][active[k]] * state->gains[active[k]];
   }
  } else {
   for(size_t band = 0; band < eq_bands; band++) {
    for(size_t j = 0; j < 4; j++) result[j] += state->channels[j & 1].output_history[j >> 1][band] * state->gains[band];
   }
  }
  for(size_t j = 0; j < 4; j++) pcm[i + j] = pcm_clamp_unit(result[j] * 4.f);
 }
}
