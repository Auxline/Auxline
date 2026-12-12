// SPDX-License-Identifier: Apache-2.0
#include <stddefer.h>
#include "text-pack.h"
#include "artist.h"
#include "music.h"
#include "shared.h"
#include "queue.h"
#include <stdlib.h>
bool artist_id_valid(strview id) { return id.size == 24 && !memcmp(id.data, "UC", 2) && yt_id_chars(id, false); }
bool yt_artist_id_norm(strview input, strview *normalized) {
 if(input.size == 28 && !memcmp(input.data, "MPLA", 4)) {
  input.data += 4;
  input.size -= 4;
 }
 if(!artist_id_valid(input)) return false;
 *normalized = input;
 return true;
}
static strview artist_copy(char *storage, strview text) {
 memcpy(storage, text.data, text.size);
 return (strview){storage, text.size};
}
static bool artist_queue_equal(const artist_queue *left, const artist_queue *right) {
 return text_equal(left->playlist_id, right->playlist_id) && text_equal(left->params, right->params) && text_equal(left->video_id, right->video_id);
}
static bool artist_queue_parse(yyjson_val *value, artist_queue *out) {
 const strview playlist_id = json_field(value, "playlistId");
 const strview params = json_field(value, "params");
 yyjson_val *video_node = yyjson_obj_get(value, "videoId");
 const strview video_id = json_text(video_node);
 if((!playlist_id.size || playlist_id.size > 128 || !yt_id_chars(playlist_id, false)) || (!params.size || params.size > 4096 || !yt_id_chars(params, true)) ||
    (video_node && !yt_video_id_ok(video_id)))
  return false;
 *out = (artist_queue){.playlist_id = playlist_id, .params = params, .video_id = video_id};
 return true;
}
static bool artist_queue_nav(yyjson_val *navigation, artist_queue *out, bool *found) {
 *found = false;
 yyjson_val *watch = yyjson_obj_get(navigation, "watchEndpoint");
 yyjson_val *playlist = yyjson_obj_get(navigation, "watchPlaylistEndpoint");
 if(!watch && !playlist) return true;
 artist_queue first = {}, second = {};
 if(watch && !artist_queue_parse(watch, &first)) return false;
 if(playlist && !artist_queue_parse(playlist, &second)) return false;
 if(watch && playlist && !artist_queue_equal(&first, &second)) return false;
 *out = watch ? first : second;
 *found = true;
 return true;
}
static bool artist_queue_action(yyjson_val *value, artist_queue *out, bool *found) {
 *found = false;
 if(!value) return true;
 yyjson_val *button = yyjson_obj_get(value, "buttonRenderer");
 return yyjson_is_obj(button) && artist_queue_nav(yyjson_obj_get(button, "navigationEndpoint"), out, found);
}
static bool artist_own_meta(artist_info *artist, bool radio, char **owner) {
 artist_queue *endpoint = radio ? &artist->radio : &artist->top_tracks;
 if(radio) {
  artist->top_tracks = (artist_queue){};
  artist->has_top_tracks = false;
 } else {
  artist->radio = (artist_queue){};
  artist->has_radio = false;
 }
 if(!(radio ? artist->has_radio : artist->has_top_tracks)) {
  artist->channel_id = (strview){};
  artist->artwork = (strview){};
  return true;
 }
 strview *fields[] = {&artist->channel_id, &artist->artwork, &endpoint->playlist_id, &endpoint->params, &endpoint->video_id};
 return pack_text(owner, fields, _Countof(fields), true, true);
}
static media_result artist_page(sources_host *host, const char *version, const char *country, strview id, bool radio, artist_info *artist, char **owner, media_error_view *error) {
 yyjson_doc *doc = nullptr;
 media_result status =
 yt_music_request(host, version, country, "https://music.youtube.com/youtubei/v1/browse?prettyPrint=false", "browseId", id, nullptr, (strview){}, &doc, error);
 if(status != result_ok) return status;
 defer yyjson_doc_free(doc);
 yyjson_val *root = yyjson_doc_get_root(doc);
 yyjson_val *header_root = yyjson_obj_get(root, "header");
 yyjson_val *immersive = yyjson_obj_get(header_root, "musicImmersiveHeaderRenderer");
 yyjson_val *responsive = yyjson_obj_get(header_root, "musicResponsiveHeaderRenderer");
 if(!immersive == !responsive) return error_set(error, media_unsupported, error_no_source, "unsupported youtube music artist page layout");
 yyjson_val *header = immersive ? immersive : responsive;
 strview channel = json_field(yyjson_obj_get(yyjson_obj_get(header, "subscriptionButton"), "subscribeButtonRenderer"), "channelId");
 char name_buffer[1024];
 strview name = yt_trim(yt_render_text(yyjson_obj_get(header, "title"), name_buffer));
 if(!artist_id_valid(channel) || !label_valid(name, 1024)) return error_set(error, media_unsupported, error_no_source, "youtube music page is not the requested public artist");
 artist_info result = {.id = id, .channel_id = channel, .name = name, .artwork = yt_thumbnail(yyjson_obj_get(header, "thumbnail"))};
 if(!artist_queue_action(yyjson_obj_get(header, "playButton"), &result.top_tracks, &result.has_top_tracks) ||
    !artist_queue_action(yyjson_obj_get(header, "startRadioButton"), &result.radio, &result.has_radio)) {
  return error_set(error, media_rejected, bad_media_err, "invalid youtube music response");
 }
 if(!result.has_top_tracks && !result.has_radio) return error_set(error, media_unsupported, error_no_source, "youtube music artist has no supported queue actions");
 *artist = result;
 artist->id = artist_copy(artist->id_storage, id);
 artist->name = artist_copy(artist->name_storage, name);
 return artist_own_meta(artist, radio, owner) ? result_ok : error_oom(error);
}
media_result yt_artist_load(sources_host *host, strview id, bool radio, media_error_view *error) {
 char version[65], country[3];
 media_result status = yt_music_config(host, version, country, error);
 if(status != result_ok) return status;
 artist_info artist = {};
 char *artist_metadata = nullptr;
 status = artist_page(host, version, country, id, radio, &artist, &artist_metadata, error);
 if(status != result_ok) return status;
 status = !(radio ? artist.has_radio : artist.has_top_tracks)
          ? error_set(error, media_unsupported, error_no_source, radio ? "youtube music artist has no radio queue" : "youtube music artist has no top tracks queue")
          : yt_music_queue(host, version, country, &artist, radio, radio ? &artist.radio : &artist.top_tracks, error);
 free(artist_metadata);
 return status;
}
