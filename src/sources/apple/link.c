// SPDX-License-Identifier: Apache-2.0
#include "link.h"
#include "ascii.h"
#include "internal/source-url.h"
static bool playlist_id_ok(strview id) {
 if(id.size <= 3 || id.size > 128 || memcmp(id.data, "pl.", 3)) return false;
 for(size_t index = 3; index < id.size; ++index) {
  const unsigned char character = (unsigned char)id.data[index];
  if(!ascii_alnum(character) && character != '-' && character != '_') return false;
 }
 return true;
}
bool apple_parse_resource(strview identifier, apple_resource *resource) {
 *resource = (typeof(*resource)){};
 strview query = identifier;
 if(!identifier.size || identifier.size > 8192 || !url_chars_ok(query) || !text_take_ci(&query, "https://")) return false;
 const strview host = text_split(&query, '/');
 if(!query.data || !srcurl_matches_domain(host.data, host.size, "music.apple.com", 15)) return false;
 strview parts = text_split(&query, '?');
 if(parts.size && parts.data[parts.size - 1] == '/') --parts.size;
 const strview storefront = text_split(&parts, '/');
 if(storefront.size != 2 || storefront.data[0] < 'a' || storefront.data[0] > 'z' || storefront.data[1] < 'a' || storefront.data[1] > 'z') return false;
 const strview type = text_split(&parts, '/');
 if(!parts.data) return false;
 const strview slug = text_split(&parts, '/');
 if(parts.data && (!slug.size || text_is(slug, ".") || text_is(slug, ".."))) return false;
 strview resource_id = parts.data ? parts : slug;
 uint32_t kind = text_is(type, "song") ? apple_song : text_is(type, "album") ? apple_album : text_is(type, "playlist") ? apple_playlist : 0;
 if(!kind || !(kind == apple_playlist ? playlist_id_ok(resource_id) : valid_id(resource_id))) return false;
 strview selected = {};
 while(query.size) {
  strview field = text_split(&query, '&');
  const strview key = text_split(&field, '=');
  if(memchr(key.data, '%', key.size)) return false;
  if(!text_is(key, "i")) continue;
  if(selected.data || !field.data || !valid_id(field)) return false;
  selected = field;
 }
 if(selected.data && kind == apple_album) {
  kind = apple_song;
  resource_id = selected;
 } else if(selected.data && (kind == apple_playlist || !text_equal(selected, resource_id))) {
  return false;
 }
 *resource = (apple_resource){.kind = kind, .storefront = storefront, .identifier = resource_id};
 return true;
}
