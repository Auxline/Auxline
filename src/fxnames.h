// SPDX-License-Identifier: Apache-2.0
#pragma once
enum filterid { eqfilter, timefilter, tremfilter, vibfilter, rotfilter, distfilter, mixfilter, lowfilter, verbfilter, filtercount };
static const char *const filternames[] = {
"equalizer", "timescale", "tremolo", "vibrato", "rotation", "distortion", "channelMix", "lowPass", "reverb",
};
