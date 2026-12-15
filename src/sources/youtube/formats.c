// SPDX-License-Identifier: Apache-2.0
#include "formats.h"
#include "player-api.h"
#include <time.h>
static bool media_url(strview url) {
 if(!yt_https_url(url)) return false;
 size_t end = 8;
 while(end < url.size && url.data[end] != '/' && url.data[end] != '?') {
  const unsigned char c = (unsigned char)url.data[end++];
  if(!((c >= 'a' && c <= 'z') || (ascii_digit(c)) || c == '-' || c == '.')) return false;
 }
 const strview host = {url.data + 8, end - 8};
 static constexpr char suffix[] = ".googlevideo.com";
 if(!text_is(host, "googlevideo.com") && (host.size <= sizeof(suffix) - 1U || memcmp(host.data + host.size - (sizeof(suffix) - 1U), suffix, sizeof(suffix) - 1U))) return false;
 return end < url.size && url.data[end] == '/' && !memchr(url.data, '#', url.size);
}
static uint64_t positive_number(yyjson_val *v) {
 if(yyjson_is_uint(v)) return yyjson_get_uint(v);
 if(yyjson_is_sint(v) && yyjson_get_sint(v) > 0) return (uint64_t)yyjson_get_sint(v);
 strview s = json_text(v);
 uint64_t n;
 return s.size <= 16 && ascii_uint(s.data, s.size, 10, UINT64_MAX, &n) ? n : 0;
}
static bool media_expiry(strview url) {
 const char *query = memchr(url.data, '?', url.size);
 if(!query) return true;
 bool seen = false;
 size_t i = (size_t)(query - url.data) + 1U;
 while(i < url.size) {
  size_t end = i;
  while(end < url.size && url.data[end] != '&') ++end;
  if(end - i >= 7 && !memcmp(url.data + i, "expire=", 7)) {
   if(seen || end - i <= 7 || end - i > 19) return false;
   int64_t seconds = 0;
   for(size_t j = i + 7U; j < end; ++j) {
    if(url.data[j] < '0' || url.data[j] > '9') return false;
    seconds = seconds * 10 + url.data[j] - '0';
   }
   const time_t now = time(nullptr);
   if(now == (time_t)-1 || seconds <= (int64_t)now + 5) return false;
   seen = true;
  }
  i = end + 1U;
 }
 return true;
}
typedef struct ranked_media {
 ref_view media;
 uint64_t rank;
} ranked_media;
static bool read_format(yyjson_val *format, ranked_media *out) {
 const strview mime = json_field(format, "mimeType");
 const bool opus = text_is(mime, "audio/webm; codecs=\"opus\"");
 const bool aac = text_is(mime, "audio/mp4; codecs=\"mp4a.40.2\"");
 yyjson_val *drc = yyjson_obj_get(format, "isDrc");
 if((!opus && !aac) || (drc && !yyjson_is_false(drc))) return false;
 const uint64_t itag = positive_number(yyjson_obj_get(format, "itag"));
 const uint64_t length = positive_number(yyjson_obj_get(format, "contentLength"));
 const uint64_t bitrate = positive_number(yyjson_obj_get(format, "bitrate"));
 if(!itag || itag > UINT16_MAX) return false;
 const bool known_length = length && length <= UINT64_C(9'007'199'254'740'991);
 const uint64_t priority = opus ? itag == 251 ? 4 : itag == 250 ? 3 : itag == 249 ? 2 : 1 : 0;
 *out = (ranked_media){.rank = (priority << 32U) | (bitrate > UINT32_MAX ? UINT32_MAX : bitrate),
                       .media = {.flags = (known_length ? media_has_len : 0) | has_mime | media_has_codec | 0x208U,
                                 .mime_type = mime,
                                 .codec = text_from(opus ? "opus" : "aac-lc"),
                                 .source_name = text_from("youtube"),
                                 .content_length = known_length ? length : 0,
                                 .itag = (uint16_t)itag}};
 return true;
}
static bool set_media_url(ranked_media *out, strview url) {
 if(!media_url(url) || !media_expiry(url)) return false;
 out->media.url = url;
 return true;
}
static bool read_format_url(yyjson_val *format, ranked_media *out) {
 return read_format(format, out) && (out->media.flags & media_has_len) && set_media_url(out, json_field(format, "url"));
}
size_t yt_audio_options(yyjson_val *root, trackopt options[32]) {
 yyjson_val *formats = yyjson_obj_get(yyjson_obj_get(root, "streamingData"), "adaptiveFormats");
 size_t count = 0;
 size_t i, n;
 yyjson_val *format;
 yyjson_arr_foreach(formats, i, n, format) {
  yyjson_val *audio = yyjson_obj_get(format, "audioTrack");
  ranked_media media;
  if(!audio || !read_format_url(format, &media)) continue;
  strview id = json_field(audio, "id"), name = json_field(audio, "displayName");
  if(!label_valid(id, 256) || !label_valid(name, 128)) return 0;
  trackopt item = {.id = id, .name = name};
  yyjson_val *def = yyjson_obj_get(audio, "audioIsDefault"), *dub = yyjson_obj_get(audio, "isAutoDubbed");
  if(def) {
   if(!yyjson_is_bool(def)) return 0;
   item.has_default = true;
   if(yyjson_is_true(def)) item.is_default = true;
  }
  if(dub) {
   if(!yyjson_is_bool(dub)) return 0;
   item.has_auto_dubbed = true;
   if(yyjson_is_true(dub)) item.is_auto_dubbed = true;
  }
  size_t j = 0;
  for(; j < count; ++j)
   if(text_equal(options[j].id, id)) break;
  if(j < count) {
   if(!text_equal(options[j].name, name) || options[j].has_default != item.has_default || options[j].is_default != item.is_default ||
      options[j].has_auto_dubbed != item.has_auto_dubbed || options[j].is_auto_dubbed != item.is_auto_dubbed)
    return 0;
   continue;
  }
  if(count == 32) return 0;
  options[count++] = item;
 }
 size_t defaults = 0;
 for(size_t k = 0; k < count; ++k) defaults += options[k].is_default;
 return count >= 2 && defaults <= 1 ? count : 0;
}
media_result yt_select_audio(sources_host *host, yyjson_val *root, uint32_t attempt, strview requested, media_error_view *error) {
 yyjson_val *details = yyjson_obj_get(root, "videoDetails");
 yyjson_val *streaming = yyjson_obj_get(root, "streamingData");
 yyjson_val *formats = yyjson_obj_get(streaming, "adaptiveFormats");
 if(!yt_finite_renderer(details) || !yyjson_is_obj(streaming) || (formats && !yyjson_is_arr(formats)))
  return error_set(error, media_unsupported, error_no_source, "unsupported youtube media");
 strview rendition = {}, preferred = {};
 bool multiple = false;
 size_t i, n;
 yyjson_val *f;
 yyjson_arr_foreach(formats, i, n, f) {
  if(requested.size) break;
  yyjson_val *audio = yyjson_obj_get(f, "audioTrack");
  const strview mime = json_field(f, "mimeType");
  if(!audio || !text_starts(mime, "audio/")) continue;
  strview a = json_field(audio, "id");
  if(!label_valid(a, 256)) return error_set(error, media_unsupported, error_no_source, "invalid audio rendition");
  if(!rendition.size) rendition = a;
  else if(!text_equal(a, rendition)) multiple = true;
  if(yyjson_is_true(yyjson_obj_get(audio, "audioIsDefault"))) {
   if(preferred.size && !text_equal(preferred, a)) return error_set(error, media_unsupported, error_no_source, "ambiguous audio rendition");
   preferred = a;
  }
 }
 if(requested.size) rendition = requested;
 else if(preferred.size) rendition = preferred;
 else if(multiple) return error_set(error, media_unsupported, error_no_source, "ambiguous audio rendition");
 ranked_media best[3] = {};
 size_t count = 0;
 yyjson_arr_foreach(formats, i, n, f) {
  const strview a = json_field(yyjson_obj_get(f, "audioTrack"), "id");
  ranked_media candidate;
  if((rendition.size && !text_equal(a, rendition)) || !read_format_url(f, &candidate)) continue;
  if(rendition.size) {
   candidate.media.rendition_id = rendition;
   candidate.media.flags |= 0x40;
  }
  bool duplicate = false;
  for(size_t j = 0; j < count; ++j) duplicate |= text_equal(best[j].media.url, candidate.media.url);
  if(duplicate) continue;
  size_t position = 0;
  while(position < count && best[position].rank >= candidate.rank) ++position;
  if(position >= _Countof(best)) continue;
  if(count < _Countof(best)) ++count;
  for(size_t j = count - 1U; j > position; --j) best[j] = best[j - 1U];
  best[position] = candidate;
 }
 if(sources_cancelled(host)) return error_set(error, result_cancelled, error_cancelled, "sources cancelled");
 if(attempt >= count) return error_set(error, media_unsupported, error_no_source, "no authorized direct audio reference available");
 return host->sink(host->sink_context, &best[attempt].media) ? result_ok : error_oom(error);
}
media_result yt_cast_select(sources_host *host, yyjson_val *root, strview script, strview requested, media_error_view *error) {
 yyjson_val *details = yyjson_obj_get(root, "videoDetails");
 yyjson_val *formats = yyjson_obj_get(yyjson_obj_get(root, "streamingData"), "adaptiveFormats");
 if(!yt_finite_renderer(details) || !yyjson_is_arr(formats)) return error_set(error, media_unsupported, error_no_source, "unsupported tvcast media");
 yyjson_val *f, *selected = nullptr;
 strview form = {};
 ranked_media media;
 size_t i, n;
 yyjson_arr_foreach(formats, i, n, f) {
  yyjson_val *audio = yyjson_obj_get(f, "audioTrack");
  ranked_media candidate;
  if((requested.size && !text_equal(json_field(audio, "id"), requested)) || !read_format(f, &candidate) || candidate.media.itag != 251) continue;
  strview value = json_field(f, "signatureCipher");
  if(!value.size) value = json_field(f, "cipher");
  if(!value.size && !json_field(f, "url").size) continue;
  if(!selected || yyjson_is_true(yyjson_obj_get(audio, "audioIsDefault"))) {
   selected = f;
   media = candidate;
   form = value;
  }
 }
 if(!selected) return error_set(error, media_unsupported, error_no_source, "no tvcast opus reference");
 yyjson_doc *resolved = nullptr;
 strview url = json_field(selected, "url");
 const char *query = url.size ? memchr(url.data, '?', url.size) : nullptr;
 const strview params = query ? (strview){query, url.size - (size_t)(query - url.data)} : (strview){};
 if(form.size || (params.size && (memmem(params.data, params.size, "?n=", 3) || memmem(params.data, params.size, "&n=", 3)))) {
  const media_result status = yt_cast_resolve(host, form, url, script, &resolved, error);
  if(status != result_ok) return status;
  url = json_field(yyjson_doc_get_root(resolved), "resolved_url");
 }
 media_result status = result_ok;
 if(!set_media_url(&media, url)) status = error_set(error, media_rejected, bad_media_err, "invalid tvcast opus reference");
 else {
  if(requested.size) {
   media.media.rendition_id = requested;
   media.media.flags |= 0x40;
  }
  if(!host->sink(host->sink_context, &media.media)) status = error_set(error, media_rejected, bad_media_err, "tvcast media could not be attached");
 }
 yyjson_doc_free(resolved);
 return status;
}
