// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "filter-names.h"
#include "../track-view.h"
#include "../audio.h"
#include <stddef.h>
#include <stdint.h>
static constexpr uint32_t envelope_bins = 32;
static constexpr uint32_t meter_bands = 8;
static constexpr uint32_t collection_has_kind = 0x00000001;
static constexpr uint32_t collection_has_id = 0x00000002;
static constexpr uint32_t collection_has_uri = 0x00000004;
static constexpr uint32_t collection_has_author = 0x00000010;
static constexpr uint32_t collection_total = 0x00000040;
static constexpr uint32_t collection_duration = 0x00000200;
static constexpr uint32_t media_has_len = 0x00000001;
static constexpr uint32_t has_mime = 0x00000002;
static constexpr uint32_t media_has_codec = 0x00000004;
typedef struct media_catalog media_catalog;
typedef struct media_resolver media_resolver;
typedef struct cancel_token cancel_token;
typedef struct results_builder media_load_result;
typedef struct media_play_id media_play_id;
typedef struct media_reference media_reference;
typedef struct media_input media_input;
typedef struct media_pipeline media_pipeline;
typedef enum media_result : uint32_t {
 result_ok = 0,
 result_bad_arg = 1,
 result_oom = 2,
 op_failed = 3,
 media_rejected = 4,
 media_unsupported = 5,
 internal_error = 6,
 result_cancelled = 7,
 result_timeout = 8,
 result_busy = 9
} media_result;
typedef enum media_error_code : uint32_t {
 error_no_matches = 0,
 error_no_source = 1,
 error_config = 2,
 bad_media_err = 3,
 error_decode = 4,
 error_encode = 5,
 error_network = 6,
 error_shutdown = 7,
 access_err = 8,
 error_congested = 9,
 error_internal = 10,
 error_cancelled = 11,
 error_timeout = 12
} media_error_code;
typedef enum load_kind { load_empty = 0, load_track = 1, load_search = 2, load_playlist = 3 } load_kind;
typedef enum collection_kind { collection_playlist = 0, collection_album = 1, collection_artist = 2, collection_mix = 3, collection_radio = 4 } collection_kind;
typedef struct media_error_view {
 media_error_code code;
 strview detail;
} media_error_view;
typedef struct collection_view {
 uint32_t kind;
 uint32_t flags;
 strview identifier;
 strview uri;
 strview artwork_url;
 strview author;
 strview author_url;
 strview source_name;
 uint64_t total_tracks;
 uint64_t known_dur_ms;
 uint64_t total_duration_ms;
 size_t loaded_tracks;
} collection_view;
typedef struct load_result_view {
 uint32_t type;
 uint32_t flags;
 const trackref *tracks;
 size_t track_count;
 strview playlist_name;
 int32_t selected_track;
 collection_view collection;
} load_result_view;
typedef struct ref_view {
 uint32_t flags;
 strview url;
 strview mime_type;
 strview codec;
 strview rendition_id;
 strview source_name;
 uint64_t content_length;
 uint16_t itag;
 int64_t src_start_ms;
 int64_t src_end_ms;
 media_input *input;
} ref_view;
typedef struct resolve_tally {
 uint64_t ok;
 uint64_t failed;
} resolve_tally;
struct ws_server;
typedef void (*resolver_done_fn)(void *user_data, media_result status, media_load_result *result, const media_error_view *error);
typedef void (*data_free_fn)(void *user_data);
typedef struct resolver_snapshot {
 size_t workers;
 size_t active;
 size_t queued;
 size_t queue_capacity;
 uint64_t accepted;
 uint64_t rejected;
 uint64_t processed;
 uint64_t cancelled_early;
 size_t pending_dispatch;
} resolver_snapshot;
typedef enum seek_outcome : uint32_t { seek_completed = 0, seek_unchanged = 1, seek_reset = 2 } seek_outcome;
typedef struct media_frame_view {
 const uint8_t *data;
 size_t size;
 uint64_t sample_pos;
} media_frame_view;
typedef struct media_reverb {
 float mix;
 float decay;
 float damping;
} media_reverb;
typedef struct media_timescale {
 float speed;
 float pitch;
 float rate;
} media_timescale;
static inline bool ts_valid(media_timescale timescale) {
 if(!(timescale.speed > 0.0f && timescale.pitch > 0.0f && timescale.rate > 0.0f)) return false;
 const double resample = (double)timescale.pitch * (double)timescale.rate;
 const double tempo = (double)timescale.speed / (double)timescale.pitch;
 return resample >= 0.25 && resample <= 4.0 && tempo >= 0.25 && tempo <= 4.0;
}
typedef struct media_tremolo {
 float frequency;
 float depth;
} media_tremolo;
typedef struct media_vibrato {
 bool enabled;
 float frequency;
 float depth;
} media_vibrato;
typedef struct filter_values {
 uint16_t present;
 float smoothing, rotation;
 media_reverb reverb;
 stereomix channel_mix;
 media_distortion distortion;
 media_tremolo tremolo, vibrato;
 media_timescale timescale;
 float gains[eq_bands];
} filter_values;
typedef struct metersnap {
 float rms[2];
 float sample_peak[2];
 float envelope[2][envelope_bins];
 float freq_probes[2][meter_bands];
} metersnap;
media_result cancel_create(cancel_token **out);
void cancel_release(cancel_token *token);
void cancel_request(cancel_token *token);
bool cancel_wanted(const cancel_token *token);
struct config;
media_result catalog_create(const struct config *cfg, media_catalog **out);
size_t catalog_names(const media_catalog *catalog, strview *names);
resolve_tally resolve_counts(const media_catalog *catalog, size_t index);
media_result catalog_select_play(media_catalog *catalog, const trackref *track, cancel_token *cancel, media_play_id **out, media_error_view *error);
media_result catalog_resolve_play(const media_play_id *identity, uint32_t attempt, cancel_token *cancel, strview rendition, media_reference **out, media_error_view *error);
void results_free(media_load_result *result);
void results_view(const media_load_result *result, load_result_view *view);
void media_ref_release(media_reference *reference);
[[nodiscard]] const ref_view *reference_view(const media_reference *reference);
void input_retain(media_input *input);
void input_release(media_input *input);
media_result resolver_create(media_catalog *catalog, struct ws_server *server, media_resolver **out);
media_result resolver_resolve(media_resolver *resolver, strview identifier, cancel_token *cancel, resolver_done_fn completion, void *user_data, data_free_fn free_user_data);
void resolver_snapshot_take(media_resolver *resolver, resolver_snapshot *snapshot);
media_result resolver_stop(media_resolver *resolver);
media_result resolver_release(media_resolver *resolver);
media_result pipeline_create(int32_t bitrate, uint32_t fade_frames, media_pipeline **out);
media_result pipeline_load(media_pipeline *pipeline, const trackref *track, bool has_expected_size, uint64_t expected_size, bool has_play_end_ms, int64_t play_end_ms,
                           media_input *input, cancel_token *cancel, media_error_view *error);
void pipeline_seek_ramp(media_pipeline *pipeline, uint32_t duration_ms, bool fade_in);
bool pipeline_seek_faded(const media_pipeline *pipeline);
void pipeline_pause_ramp(media_pipeline *pipeline, uint32_t duration_ms, bool fade_in);
bool pipeline_pause_faded(const media_pipeline *pipeline);
media_result pipeline_next_frame(media_pipeline *pipeline, media_frame_view *frame, media_error_view *error);
seek_outcome pipeline_seek(media_pipeline *pipeline, int64_t position_ms, media_error_view *error);
media_result pipeline_set_end(media_pipeline *pipeline, bool has_play_end_ms, int64_t play_end_ms, int64_t resume_ms, bool *continues, media_error_view *error);
media_result pipeline_set_cancel(media_pipeline *pipeline, cancel_token *cancel);
void pipeline_set_volume(media_pipeline *pipeline, int32_t volume_percent);
media_result pipeline_set_bitrate(media_pipeline *pipeline, int32_t bitrate);
media_result pipeline_set_smoothing(media_pipeline *pipeline, uint32_t frames);
bool pipeline_filters(media_pipeline *pipeline, const filter_values *values);
void pipeline_enable_levels(media_pipeline *pipeline, bool enabled);
void pipeline_reset_levels(media_pipeline *pipeline);
[[nodiscard]] const metersnap *pipeline_take_levels(media_pipeline *pipeline);
void pipeline_release(media_pipeline *pipeline);
