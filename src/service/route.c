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
 if(!session_id_valid(data, session_id_len)) return false;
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
 if(path.size <= fixed_size || path.size > fixed_size + 20U) return false;
 const strview guild = {path.data ? path.data + fixed_size : nullptr, path.size - fixed_size};
 if(!discord_id_valid(guild) || !route_id(path, suffix, session_id)) return false;
 *guild_id = guild;
 return true;
}
static bool query_part_matches(strview input, const char *key, bool *matches) {
 const size_t key_size = strlen(key);
 bool key_equal = true;
 size_t decoded_size = 0;
 for(size_t index = 0; index < input.size; ++index) {
  unsigned char value;
  if(!url_byte(input, &index, &value, true) || !value || decoded_size >= 8192UL + 1U) return false;
  if(decoded_size >= key_size || value != (unsigned char)key[decoded_size]) key_equal = false;
  ++decoded_size;
 }
 *matches = key_equal && decoded_size == key_size;
 return true;
}
static bool query_value(strview query, const char *key, strview *raw_value, bool *found) {
 *found = false;
 while(query.size) {
  strview value = text_split(&query, '&');
  const strview name = text_split(&value, '=');
  bool matches;
  if(!query_part_matches(name, key, &matches)) return false;
  if(!matches) continue;
  if(*found) return false;
  *found = true;
  *raw_value = value;
 }
 return true;
}
bool route_track(strview query, const char *key, char *output, size_t capacity, size_t *size) {
 strview raw;
 bool found;
 return query_value(query, key, &raw, &found) && found && url_decode(raw, output, capacity, size, true, true) && *size != 0;
}
bool route_load_id(strview query, char *output, size_t capacity, size_t *size) {
 return query.size <= 8192 && route_track(query, "identifier", output, capacity, size) && *size <= 2048;
}
bool route_no_replace(strview query, bool *no_replace) {
 strview raw_value;
 bool found;
 if(!query_value(query, "noReplace", &raw_value, &found)) return false;
 *no_replace = false;
 if(!found) return true;
 char decoded_value[6];
 size_t decoded_len = 0;
 if(!url_decode(raw_value, decoded_value, sizeof(decoded_value), &decoded_len, true, true)) return false;
 const strview value = {decoded_value, decoded_len};
 *no_replace = text_is(value, "true");
 return *no_replace || text_is(value, "false");
}
