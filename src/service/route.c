// SPDX-License-Identifier: Apache-2.0
#include "route.h"
#include "form.h"
#include "../session/id.h"
#include "../protocol/responses.h"
#include <string.h>
static constexpr size_t session_end = sizeof("/sessions/") - 1U + session_id_len;
static bool route_id(strview path, size_t suffix, strview *id) {
 if(path.size < session_end + suffix || !text_starts(path, "/sessions/") || (suffix && memcmp(path.data + session_end, "/players/", suffix))) return false;
 const char *data = path.data + sizeof("/sessions/") - 1U;
 *id = (strview){data, session_id_len};
 return true;
}
bool route_session(strview path, strview *session_id) { return path.size == session_end && route_id(path, 0, session_id); }
bool route_players(strview path, strview *session_id) {
 const size_t suffix = sizeof("/players/") - 2U;
 return path.size == session_end + suffix && route_id(path, suffix, session_id);
}
bool route_player(strview path, strview *session_id, strview *guild_id) {
 const size_t suffix = sizeof("/players/") - 1U;
 const size_t fixed_size = session_end + suffix;
 if(path.size <= fixed_size) return false;
 const strview guild = {path.data + fixed_size, path.size - fixed_size};
 if(!discord_id_valid(guild) || !route_id(path, suffix, session_id)) return false;
 *guild_id = guild;
 return true;
}
static strview query_value(strview query, const char *key) {
 strview raw_value = {};
 while(query.size) {
  strview value = text_split(&query, '&');
  const strview name = text_split(&value, '=');
  if(text_is(name, key)) raw_value = value.data ? value : (strview){name.data + name.size, 0};
 }
 return raw_value;
}
bool route_track(strview query, const char *key, char *output, size_t capacity, size_t *size) {
 const strview raw = query_value(query, key);
 return raw.data && url_decode(raw, output, capacity, size, true) && *size != 0;
}
bool route_no_replace(strview query) {
 const strview raw_value = query_value(query, "noReplace");
 char decoded_value[6];
 size_t decoded_len = 0;
 return raw_value.data && url_decode(raw_value, decoded_value, sizeof(decoded_value), &decoded_len, true) && text_is((strview){decoded_value, decoded_len}, "true");
}
