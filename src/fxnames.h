// SPDX-License-Identifier: Apache-2.0
#pragma once
enum filterid { eqfilter, timeflt, tremflt, vibfilter, rotfilter, distflt, mixfilter, lowfilter, verbflt, nfilters };
static const char *const fltnames[] = {
"equalizer", "timescale", "tremolo", "vibrato", "rotation", "distortion", "channelMix", "lowPass", "reverb",
};
