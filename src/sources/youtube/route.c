// SPDX-License-Identifier: Apache-2.0
#include "route.h"
#include "artist.h"
#include "form.h"
#include "playlist.h"
#include "shared.h"
static bool split_parameter(strview raw, const char *name, strview *out) {
 while(raw.size) {
  strview value = text_split(&raw, '&');
  const strview key = text_split(&value, '=');
  if(!value.data || !text_is(key, name)) continue;
  if(out->data) return false;
  *out = value;
 }
 return true;
}
bool route_decode_param(strview raw, char *buffer, size_t capacity, strview *out) {
 size_t used;
 if(!url_decode(raw, buffer, capacity, &used, false, true)) return false;
 *out = (strview){buffer, used};
 return true;
}
static bool timestamp_number(strview raw, size_t *i, int64_t *number) {
 const size_t start = *i;
 *number = 0;
 while(*i < raw.size && raw.data[*i] >= '0' && raw.data[*i] <= '9') {
  *number = *number * 10 + raw.data[*i] - '0';
  if(*number > yt_max_ms / 1000) return false;
  ++*i;
 }
 return *i > start;
}
static bool timestamp(strview raw, int64_t *position) {
 if(!raw.size || raw.size > 24) return false;
 size_t i = 0;
 int64_t number, total = 0;
 if(!timestamp_number(raw, &i, &number)) return false;
 if(i == raw.size || raw.data[i] == ':') {
  total = number;
  if(i < raw.size && !yt_clock_tail(raw, i, &total)) return false;
 } else {
  unsigned previous = 3;
  for(;;) {
   if(i == raw.size) return false;
   const char unit = raw.data[i++];
   const unsigned rank = unit == 'h' ? 2 : unit == 'm' ? 1 : unit == 's' ? 0 : 3;
   if(rank >= previous) return false;
   previous = rank;
   total += number * (rank == 2 ? 3600 : rank == 1 ? 60 : 1);
   if(i == raw.size) break;
   if(!timestamp_number(raw, &i, &number)) return false;
  }
 }
 if(total > yt_max_ms / 1000) return false;
 *position = total * 1000;
 return true;
}
static bool route_base(strview raw, sources_route *out) {
 *out = (sources_route){.type = load_track};
 if(text_take(&raw, "ytsearch:") || (out->music = text_take(&raw, "ytmsearch:"))) {
  out->type = load_search;
  out->query = raw;
  out->valid = raw.size > 0 && raw.size <= 512;
  return true;
 }
 if(yt_video_id_ok(raw)) {
  out->video = raw;
  out->valid = true;
  return true;
 }
 const bool secure = text_take_ci(&raw, "https://");
 if(!secure && !text_take_ci(&raw, "http://")) return false;
 const bool short_host = text_take_ci(&raw, "youtu.be/");
 const bool embed_host = !short_host && (text_take_ci(&raw, "www.youtube-nocookie.com/") || text_take_ci(&raw, "youtube-nocookie.com/"));
 const bool music_host = !short_host && !embed_host && text_take_ci(&raw, "music.youtube.com/");
 if(!short_host && !embed_host && !music_host && !text_take_ci(&raw, "www.youtube.com/") && !text_take_ci(&raw, "youtube.com/") && !text_take_ci(&raw, "m.youtube.com/"))
  return false;
 strview fragment = raw;
 strview params = text_split(&fragment, '#');
 strview path = text_split(&params, '?');
 if(path.size && path.data[path.size - 1] == '/') --path.size;
 if(!short_host && !embed_host && (music_host ? text_is(path, "search") : (text_is(path, "results") || text_is(path, "search")))) {
  out->music = music_host;
  out->type = load_search;
  strview query = {}, alternate = {};
  if(!split_parameter(params, "search_query", &query) || !split_parameter(params, "q", &alternate) || (query.data && alternate.data)) return true;
  out->query = query.data ? query : alternate;
  out->encoded_query = true;
  out->valid = out->query.size > 0 && out->query.size <= 1536;
  return true;
 }
 strview start = {}, time = {}, video = {};
 if(!split_parameter(params, "v", &video) || !split_parameter(params, "list", &out->list) || !split_parameter(params, "t", &time) || !split_parameter(params, "start", &start) ||
    !split_parameter(fragment, "t", &time) || !split_parameter(fragment, "start", &start) || (time.data && start.data))
  return true;
 strview offset = time.data ? time : start;
 if(offset.data) {
  char decoded[24];
  if(!route_decode_param(offset, decoded, sizeof(decoded), &offset) || !timestamp(offset, &out->position)) return true;
  out->has_position = true;
 }
 if(music_host && secure && !video.data && !out->list.data && !out->has_position) {
  const bool channel = path.size > 8 && !memcmp(path.data, "channel/", 8);
  const bool browse = path.size > 7 && !memcmp(path.data, "browse/", 7);
  strview candidate = channel ? (strview){path.data + 8, path.size - 8} : browse ? (strview){path.data + 7, path.size - 7} : (strview){};
  strview normalized = {};
  const bool valid = channel ? artist_id_valid(candidate) : browse && yt_artist_id_norm(candidate, &normalized);
  if(valid) {
   if(channel) normalized = candidate;
   out->type = load_playlist;
   out->artist = true;
   out->artist_id = normalized;
   out->valid = true;
   return true;
  }
 }
 if(music_host && text_take(&path, "browse/MPREb")) {
  out->type = load_playlist;
  out->album = true;
  out->valid = !out->list.data && !video.data && !out->has_position && path.size > 0 && path.size <= 120;
  out->list = (strview){path.data - 5, path.size + 5};
  out->valid &= yt_playlist_id_ok(out->list);
  return true;
 }
 if(music_host && text_take(&path, "browse/VL")) {
  if(video.data || out->list.data || out->has_position) return true;
  out->list = path;
 } else if(short_host || (embed_host && text_take(&path, "embed/")) ||
           (!embed_host && (text_take(&path, "shorts/") || text_take(&path, "embed/") || text_take(&path, "live/") || text_take(&path, "v/")))) {
  if(video.data || !yt_video_id_ok(path)) return true;
  out->video = path;
 } else if(!embed_host && text_is(path, "watch")) {
  if(!yt_video_id_ok(video)) return true;
  out->video = video;
 } else if(embed_host || !text_is(path, "playlist") || video.data || !out->list.data) return true;
 if(out->list.data) {
  out->type = load_playlist;
  out->valid =
  yt_playlist_id_ok(out->list) && (!yt_mix_id(out->list) || out->video.data) && (!out->video.data || yt_video_id_ok(out->video)) && (!out->has_position || out->video.data);
 } else {
  out->type = load_track;
  out->valid = yt_video_id_ok(out->video);
 }
 return true;
}
bool route_parse(strview raw, sources_route *out) {
 const bool artist = text_take(&raw, "ytmartist:");
 const bool radio = !artist && text_take(&raw, "ytmradio:");
 if(artist || radio) {
  *out = (sources_route){.type = load_playlist, .artist = true, .radio = radio};
  raw = yt_trim(raw);
  if(!raw.size || raw.size > 2048) return true;
  if(yt_artist_id_norm(raw, &out->artist_id)) {
   out->valid = true;
   return true;
  }
  sources_route parsed;
  if(route_base(raw, &parsed) && parsed.valid && parsed.artist) {
   out->artist_id = parsed.artist_id;
   out->valid = true;
  }
  return true;
 }
 const bool music = text_take(&raw, "ytmrec:");
 if(!music && !text_take(&raw, "ytrec:")) return route_base(raw, out);
 sources_route seed;
 const bool valid = route_base(raw, &seed) && seed.valid && yt_video_id_ok(seed.video) && (!music || yt_video_id_ok(raw) || text_starts(raw, "https://music.youtube.com/watch?"));
 *out = (sources_route){.type = load_search, .related = true, .music = music, .valid = valid};
 if(valid) out->video = seed.video;
 return true;
}
bool sources_matches(strview identifier, uint32_t *type) {
 sources_route r;
 if(!route_parse(identifier, &r)) return false;
 *type = r.type;
 return true;
}
