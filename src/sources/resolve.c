// SPDX-License-Identifier: Apache-2.0
#include "catalog-limits.h"
#include "../config/config.h"
#include "../log/log.h"
#include "amazon/client.h"
#include "audius/client.h"
#include "bandcamp/client.h"
#include "apple/client.h"
#include "deezer/client.h"
#include "fetch.h"
#include "internal/error.h"
#include "internal/source-url.h"
#include "lookup.h"
#include "soundcloud/api.h"
#include "soundcloud/client.h"
#include "spotify/client.h"
#include "../media/fetch/results.h"
#include "webcurl.h"
#include "sources.h"
#include <stdlib.h>
#include <string.h>
bool sources_cancelled(void *opaque) {
 sources_host *r = opaque;
 return cancel_wanted(r->cancel) || webcurl_now_ms() >= r->deadline;
}
media_result sources_get(sources_host *r, const sources_http *input, strview *body, HttpReply **owner, media_error_view *error) {
 const int64_t remaining = r->deadline - webcurl_now_ms();
 if(remaining <= 0) return error_set(error, result_timeout, error_timeout, "resolution deadline expired");
 const fetch_request request = {.url = input->url,
                                .allowed_host = text_starts(input->url, "https://cipher.kikkia.dev/")         ? text_from("cipher.kikkia.dev")
                                                : text_starts(input->url, "https://youtubei.googleapis.com/") ? text_from("youtubei.googleapis.com")
                                                  : text_starts(input->url, "https://music.youtube.com/")     ? text_from("music.youtube.com")
                                                                                                              : text_from("www.youtube.com"),
                                .user_agent = input->user_agent,
                                .body = input->body,
                                .headers = input->headers,
                                .header_count = input->header_count,
                                .response_limit = 4U * 1024U * 1024U,
                                .timeout_ms = remaining < 9000 ? (uint32_t)remaining : 9000,
                                .connect_timeout_ms = 5000,
                                .method = input->body.size ? fetch_post : fetch_get,
                                .is_cancelled = sources_cancelled,
                                .cancel_context = r,
                                .session = &r->session,
                                .body_enough = input->body_enough,
                                .body_context = input->body_context};
 HttpReply *response = nullptr;
 long code = 0;
 media_result status = sources_fetch(&request, &response, &code, error);
 if(input->http_status) *input->http_status = code;
 if(status != result_ok) return status;
 if(code != 200) {
  reply_free(response);
  return error_set(error, media_rejected, error_network, "upstream http request failed");
 }
 *owner = response;
 *body = reply_text(response);
 return result_ok;
}
bool sources_collection(sources_host *host, int32_t selected, strview name, const collection_view *collection, bool partial) {
 results_select(host->builder, selected);
 results_set_partial(host->builder, partial);
 return results_set_collection(host->builder, name, collection);
}
static media_result provider_load(sources_host *r, const sources_entry *entry, strview id, bool search, media_error_view *error) {
 if(text_is(entry->name, "audius")) return audius_load(id, search, sources_cancelled, r, &r->builder, error);
 if(text_is(entry->name, "bandcamp")) return bc_load(id, search, sources_cancelled, r, &r->builder, error);
 if(!entry->load) return error_set(error, media_unsupported, error_no_source, "unsupported source operation");
 if(text_take(&id, entry->prefixes[0])) search = true;
 if(search && !entry->search) return provider_search(entry->name, id, sources_cancelled, r, &r->builder, error);
 return (search ? entry->search : entry->load)(id, sources_cancelled, r, &r->builder, error);
}
media_result sources_resolve(const sources_entry *entry, strview id, bool search, cancel_token *cancel, int64_t deadline, results_builder **result, media_error_view *error) {
 sources_host r = {.cancel = cancel, .deadline = deadline};
 media_result status;
 if(text_is(entry->name, "youtube")) {
  char query[522];
  if(search) {
   if(!id.size || id.size > 512) return error_set(error, result_bad_arg, bad_media_err, "invalid search");
   memcpy(query, "ytmsearch:", 10);
   memcpy(query + 10, id.data, id.size);
   id = (strview){query, id.size + 10};
  }
  uint32_t type;
  if(!sources_matches(id, &type)) return error_set(error, media_unsupported, error_no_source, "unsupported identifier");
  r.builder = results_create(type);
  if(!r.builder) return error_oom(error);
  status = sources_load(&r, id, error);
 } else status = provider_load(&r, entry, id, search, error);
 fetch_close(&r.session);
 if(webcurl_now_ms() >= deadline && !cancel_wanted(cancel)) status = error_set(error, result_timeout, error_timeout, "resolution deadline expired");
 return results_finish(result, r.builder, status);
}
media_result resolve_media(const sources_entry *entry, strview id, uint32_t attempt, strview rendition, cancel_token *cancel, int64_t deadline, media_sink sink, void *context,
                           media_error_view *error) {
 const strview source = entry->name;
 const bool debug = !text_is(source, "youtube") && log_enabled(log_debug);
 const int64_t started = debug ? webcurl_now_ms() : 0;
 sources_host r = {.cancel = cancel, .deadline = deadline, .sink = sink, .sink_context = context};
 media_result status;
 if(text_is(source, "audius") || text_is(source, "bandcamp")) {
  if(rendition.size) return error_set(error, media_unsupported, error_no_source, "unsupported media rendition");
  status = text_is(source, "audius") ? audius_media(id, sources_cancelled, &r, sink, context, error) : bc_media(id, sources_cancelled, &r, sink, context, error);
 } else if(text_is(source, "soundcloud")) {
  if(rendition.size) return error_set(error, media_unsupported, error_no_source, "unsupported media rendition");
  status = sc_media(id, &r.session, sources_cancelled, &r, sink, context, error);
 } else if(text_is(source, "youtube")) status = sources_media(&r, id, attempt, rendition, error);
 else return error_set(error, media_unsupported, error_no_source, "unsupported media");
 fetch_close(&r.session);
 if(webcurl_now_ms() >= deadline && !cancel_wanted(cancel)) return error_set(error, result_timeout, error_timeout, "resolution deadline expired");
 if(debug && status == result_ok) {
  size_t offset = id.size;
  while(offset && id.data[offset - 1] != ':') --offset;
  log_line(log_debug, source.data, "%s · %.*s · %s", text_is(source, "soundcloud") ? "aac" : "mp3", (int)(id.size - offset), id.data + offset,
           log_ms(webcurl_now_ms() - started).text);
 }
 return status;
}
size_t search_max = 20;
size_t collection_max = 100;
static size_t clamp_limit(size_t value, size_t maximum) { return value == 0 || value > maximum ? maximum : value; }
media_result sources_initialize(const config *cfg) {
 search_max = clamp_limit(cfg->search_limit, search_cap);
 collection_max = clamp_limit(cfg->playlist_limit, collection_cap);
 const strview token = cfg->oauth && cfg->token ? text_from(cfg->token) : (strview){};
 const media_result status = yt_configure(cfg->clients, cfg->client_count, token);
 if(status != result_ok || !cfg->source_count) return status;
 return http_initialize() ? result_ok : op_failed;
}
const sources_entry sources_entries[sources_len] = {
{{"youtube", 7},
 (const char *const[]){"youtube.com", "music.youtube.com", "youtu.be", "youtube-nocookie.com", nullptr},
 {"ytsearch:", "ytmsearch:", "ytmartist:", "ytmradio:", "ytrec:", "ytmrec:"},
 true,
 nullptr,
 nullptr},
{{"spotify", 7}, (const char *const[]){"open.spotify.com", nullptr}, {"spsearch:", "spotify:"}, false, spotify_client_load, nullptr},
{{"applemusic", 10}, (const char *const[]){"music.apple.com", nullptr}, {"apsearch:"}, false, apple_client_load, nullptr},
{{"soundcloud", 10}, (const char *const[]){"soundcloud.com", "on.soundcloud.com", nullptr}, {"scsearch:"}, true, sc_client_load, nullptr},
{{"deezer", 6}, (const char *const[]){"deezer.com", nullptr}, {"dzsearch:", "deezer:"}, false, deezer_client_load, deezer_client_search},
{{"amazonmusic", 11}, amazon_domains, {"amsearch:"}, false, amazon_load, amazon_search},
{{"audius", 6}, (const char *const[]){"audius.co", nullptr}, {"audius:", "ausearch:"}, true, nullptr, nullptr},
{{"bandcamp", 8}, (const char *const[]){"bandcamp.com", nullptr}, {"bandcamp:", "bcsearch:"}, true, nullptr, nullptr},
};
size_t source_index(strview name) {
 for(size_t i = 0; i < sources_len; ++i)
  if(text_equal(sources_entries[i].name, name)) return i;
 return sources_len;
}
bool source_domain(const sources_entry *source, strview host) {
 for(const char *const *domain = source->domains; *domain; ++domain)
  if(srcurl_matches_domain(host.data, host.size, *domain, strlen(*domain))) return true;
 return false;
}
