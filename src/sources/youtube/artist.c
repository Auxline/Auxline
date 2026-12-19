// SPDX-License-Identifier: Apache-2.0
#include <stddefer.h>
#include "text-pack.h"
#include "shared.h"
#include "music.h"
#include "queue.h"
#include <stdlib.h>
bool artist_id_valid(strview id) { return id.size == 24 && !memcmp(id.data, "UC", 2) && yt_id_chars(id, false); }
bool yt_artist_id_norm(strview input, strview *normalized) {
 if(input.size == 28) text_take(&input, "MPLA");
 if(!artist_id_valid(input)) return false;
 *normalized = input;
 return true;
}
static bool artist_queue_equal(const artist_queue *left, const artist_queue *right) {
 return text_equal(left->playlist_id, right->playlist_id) && text_equal(left->params, right->params) && text_equal(left->video_id, right->video_id);
}
static bool artist_queue_parse(yyjson_val *value, artist_queue *out) {
 const strview playlist_id = json_field(value, "playlistId");
 const strview params = json_field(value, "params");
 yyjson_val *video_node = yyjson_obj_get(value, "videoId");
 const strview video_id = json_text(video_node);
 if(!playlist_id.size || !params.size || (video_node && !yt_video_id_ok(video_id))) return false;
 *out = (artist_queue){.playlist_id = playlist_id, .params = params, .video_id = video_id};
 return true;
}
static bool artist_queue_action(yyjson_val *value, artist_queue *out) {
 if(!value) return true;
 yyjson_val *button = yyjson_obj_get(value, "buttonRenderer");
 if(!yyjson_is_obj(button)) return false;
 yyjson_val *navigation = yyjson_obj_get(button, "navigationEndpoint");
 yyjson_val *watch = yyjson_obj_get(navigation, "watchEndpoint");
 yyjson_val *playlist = yyjson_obj_get(navigation, "watchPlaylistEndpoint");
 if(watch && !artist_queue_parse(watch, out)) return false;
 if(!playlist) return true;
 if(!watch) return artist_queue_parse(playlist, out);
 artist_queue other;
 return artist_queue_parse(playlist, &other) && artist_queue_equal(out, &other);
}
static media_result artist_page(sources_host *host, bool radio, artist_info *artist, artist_queue *endpoint, char **owner, media_error_view *error) {
 yyjson_doc *doc = nullptr;
 media_result status = yt_innertube(host, yt_music, "browse", "browseId", artist->id, nullptr, (strview){}, &doc, error);
 if(status != result_ok) return status;
 defer yyjson_doc_free(doc);
 yyjson_val *root = yyjson_doc_get_root(doc);
 yyjson_val *header_root = yyjson_obj_get(root, "header");
 yyjson_val *immersive = yyjson_obj_get(header_root, "musicImmersiveHeaderRenderer");
 yyjson_val *responsive = yyjson_obj_get(header_root, "musicResponsiveHeaderRenderer");
 if(!immersive && !responsive) return error_set(error, media_unsupported, error_no_source, "unsupported youtube music artist page layout");
 yyjson_val *header = immersive ? immersive : responsive;
 strview channel = json_field(yyjson_obj_get(yyjson_obj_get(header, "subscriptionButton"), "subscribeButtonRenderer"), "channelId");
 char name_buffer[1024];
 strview name = yt_trim(yt_render_text(yyjson_obj_get(header, "title"), name_buffer));
 if(!channel.size || !name.size) return error_set(error, media_unsupported, error_no_source, "youtube music page is not the requested public artist");
 artist_queue top = {}, station = {};
 if(!artist_queue_action(yyjson_obj_get(header, "playButton"), &top) || !artist_queue_action(yyjson_obj_get(header, "startRadioButton"), &station))
  return error_set(error, media_rejected, bad_media_err, "invalid youtube music response");
 if(!top.playlist_id.size && !station.playlist_id.size) return error_set(error, media_unsupported, error_no_source, "youtube music artist has no supported queue actions");
 *endpoint = radio ? station : top;
 if(!endpoint->playlist_id.size)
  return error_set(error, media_unsupported, error_no_source, radio ? "youtube music artist has no radio queue" : "youtube music artist has no top tracks queue");
 artist->name = name;
 artist->channel_id = channel;
 artist->artwork = yt_thumbnail(yyjson_obj_get(header, "thumbnail"));
 strview *fields[] = {&artist->name, &artist->channel_id, &artist->artwork, &endpoint->playlist_id, &endpoint->params, &endpoint->video_id};
 *owner = pack_text(0, fields, _Countof(fields), true);
 return *owner ? result_ok : error_oom(error);
}
media_result yt_artist_load(sources_host *host, strview id, bool radio, media_error_view *error) {
 artist_info artist = {.id = id};
 artist_queue endpoint;
 char *metadata = nullptr;
 media_result status = artist_page(host, radio, &artist, &endpoint, &metadata, error);
 if(status != result_ok) return status;
 defer free(metadata);
 return yt_music_queue(host, &artist, radio, &endpoint, error);
}
