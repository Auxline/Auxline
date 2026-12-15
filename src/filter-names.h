// SPDX-License-Identifier: Apache-2.0
#pragma once
enum filter_id { eq_filter, time_filter, trem_filter, vib_filter, rot_filter, dist_filter, mix_filter, low_filter, verb_filter, filter_count };
static const char *const filter_names[] = {
"equalizer", "timescale", "tremolo", "vibrato", "rotation", "distortion", "channelMix", "lowPass", "reverb",
};
