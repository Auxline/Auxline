// SPDX-License-Identifier: Apache-2.0
#include "meter.h"
#include <math.h>
#include <string.h>
typedef double GoertzelLanes [[gnu::vector_size(32)]];
static const double goertzel_coeffs[meter_bands] = {
1.999732275819124, 1.998929174952731, 1.995717846477207, 1.982889722747621, 1.931851652578137, 1.732050807568877, 1.0, 0.0,
};
static double clamp_unit(double value) {
 if(value < -1.0) return -1.0;
 if(value > 1.0) return 1.0;
 return value;
}
[[gnu::always_inline]] static inline void accumulate(double sample, GoertzelLanes first[2], GoertzelLanes second[2], double *sum_squares, double *sample_peak, double *envelope) {
 const double magnitude = fabs(sample);
 *sum_squares += sample * sample;
 if(magnitude > *sample_peak) *sample_peak = magnitude;
 if(magnitude > *envelope) *envelope = magnitude;
 const GoertzelLanes broadcast = {sample, sample, sample, sample};
 for(size_t half = 0; half < 2; ++half) {
  GoertzelLanes coefficients;
  memcpy(&coefficients, goertzel_coeffs + half * 4, sizeof(coefficients));
  const GoertzelLanes next = broadcast + coefficients * first[half] - second[half];
  second[half] = first[half];
  first[half] = next;
 }
}
static void complete_window(meter *observer) {
 metersnap *snapshot = &observer->done_snapshot;
 const double window_samples = (double)meterring;
 for(size_t channel = 0; channel < 2; ++channel) {
  snapshot->rms[channel] = (float)sqrt(observer->window.sum_squares[channel] / window_samples);
  snapshot->sample_peak[channel] = (float)observer->window.sample_peak[channel];
  for(size_t bin = 0; bin < envelope_bins; ++bin) snapshot->envelope[channel][bin] = (float)observer->window.envelope[channel][bin];
  for(size_t probe = 0; probe < meter_bands; ++probe) {
   const double first = observer->window.goertzel_first[channel][probe];
   const double second = observer->window.goertzel_second[channel][probe];
   const double coefficient = goertzel_coeffs[probe];
   const double power = fmax(0.0, first * first + second * second - coefficient * first * second);
   const double amplitude = 2.0 * sqrt(power) / window_samples;
   snapshot->freq_probes[channel][probe] = (float)clamp_unit(amplitude);
  }
 }
 observer->completed = true;
 observer->window = (struct meter_window){};
}
void meter_enable(meter *observer, bool enabled) {
 if(observer->enabled == enabled) return;
 observer->enabled = enabled;
 meter_reset(observer);
}
void meter_reset(meter *observer) {
 observer->completed = false;
 observer->window = (struct meter_window){};
}
void meter_push(meter *observer, const float *interleaved) {
 if(!observer->enabled || observer->completed) return;
 GoertzelLanes first[2][2];
 GoertzelLanes second[2][2];
 memcpy(first, observer->window.goertzel_first, sizeof(first));
 memcpy(second, observer->window.goertzel_second, sizeof(second));
 double sum_squares[2], sample_peak[2];
 memcpy(sum_squares, observer->window.sum_squares, sizeof(sum_squares));
 memcpy(sample_peak, observer->window.sample_peak, sizeof(sample_peak));
 const size_t bin_width = meterring / envelope_bins;
 size_t bin = observer->window.sample_count / bin_width;
 size_t boundary = (bin + 1U) * bin_width - observer->window.sample_count;
 size_t frame_sample = 0;
 while(frame_sample < framesamples) {
  const size_t end = boundary < framesamples ? boundary : framesamples;
  double envelope[2] = {observer->window.envelope[0][bin], observer->window.envelope[1][bin]};
  for(; frame_sample < end; ++frame_sample) {
   const double left = clamp_unit((double)interleaved[frame_sample * 2]);
   const double right = clamp_unit((double)interleaved[frame_sample * 2 + 1]);
   accumulate(left, first[0], second[0], &sum_squares[0], &sample_peak[0], &envelope[0]);
   accumulate(right, first[1], second[1], &sum_squares[1], &sample_peak[1], &envelope[1]);
  }
  observer->window.envelope[0][bin] = envelope[0];
  observer->window.envelope[1][bin] = envelope[1];
  ++bin;
  boundary += bin_width;
 }
 memcpy(observer->window.goertzel_first, first, sizeof(first));
 memcpy(observer->window.goertzel_second, second, sizeof(second));
 memcpy(observer->window.sum_squares, sum_squares, sizeof(sum_squares));
 memcpy(observer->window.sample_peak, sample_peak, sizeof(sample_peak));
 observer->window.sample_count += framesamples;
 if(observer->window.sample_count == meterring) complete_window(observer);
}
const metersnap *meter_take(meter *observer) {
 if(!observer->completed) return nullptr;
 observer->completed = false;
 return &observer->done_snapshot;
}
