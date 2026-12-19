// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "fetch.h"
#include "../media/fetch/results.h"
#include "../media/media.h"
typedef struct sources_host sources_host;
typedef struct ref_view {
 strview url;
 uint64_t content_length;
 bool immutable, hls;
} ref_view;
typedef media_result (*provider_media_fn)(sources_host *, strview, uint32_t, strview, media_error_view *);
typedef media_result (*provider_fn)(strview, cancel_check, void *, results_builder **, media_error_view *);
typedef struct sources_entry {
 strview name;
 const char *const *domains;
 const char *prefixes[6];
 provider_media_fn media;
 provider_fn load, search;
} sources_entry;
static constexpr size_t sources_len = 8;
extern const sources_entry sources_entries[sources_len];
size_t source_index(strview name);
bool source_domain(const sources_entry *source, strview host);
typedef struct sources_http {
 strview url;
 strview user_agent;
 strview body;
 const strview *headers;
 size_t header_count;
 bool (*body_enough)(void *context, strview prefix);
 void *body_context;
 long *http_status;
} sources_http;
struct sources_host {
 cancel_token *cancel;
 int64_t deadline;
 results_builder *builder;
 ref_view *media;
 fetch_session session;
};
bool publish_media(sources_host *host, ref_view media);
bool sources_cancelled(void *opaque);
media_result sources_get(sources_host *host, const sources_http *input, strview *body, HttpReply **owner, media_error_view *error);
bool sources_collection(sources_host *host, int32_t selected, strview name, const collection_view *collection, bool partial);
media_result sources_load(sources_host *host, strview id, bool search, media_error_view *error);
media_result sources_media(sources_host *host, strview id, uint32_t attempt, strview requested, media_error_view *error);
media_result yt_configure(char *const *clients, size_t count, strview token);
media_result sources_initialize(const struct config *cfg);
media_result sources_resolve(const sources_entry *entry, strview id, bool search, cancel_token *cancel, int64_t deadline_ms, results_builder **result, media_error_view *error);
media_result resolve_media(const sources_entry *entry, strview id, uint32_t attempt, strview rendition, cancel_token *cancel, int64_t deadline_ms, ref_view *out,
                           media_error_view *error);
