// SPDX-License-Identifier: Apache-2.0
#include "../ascii.h"
#include <stddefer.h>
#include "../text.h"
#include "config.h"
#include "../filter-names.h"
#include "../audio.h"
#include "../sources/catalog-limits.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static constexpr size_t config_max_bytes = 65536;
static bool fail(const char **error, const char *message) {
 *error = message;
 return false;
}
static bool blank(char c) { return c == ' ' || c == '\t' || c == '\r'; }
void config_free(config *config) {
 if(!config) return;
 free(config->host);
 free(config->password);
 free(config->token);
 free(config->sources);
 free(config->clients);
 free(config);
}
static char *read_config(size_t *length, const char **error) {
 char *buffer = malloc(config_max_bytes + 1);
 if(!buffer) {
  *error = "out of memory";
  return nullptr;
 }
 FILE *file = fopen("auxline.conf", "rb");
 if(!file && errno == ENOENT) {
  *length = 0;
  return buffer;
 }
 if(file) {
  *length = fread(buffer, 1, config_max_bytes + 1, file);
  const bool failed = ferror(file) != 0;
  fclose(file);
  if(!failed) {
   if(*length > config_max_bytes) *error = "configuration file exceeds 65536 bytes";
   else if(memchr(buffer, 0, *length)) *error = "configuration contains a raw nul byte";
   else return buffer;
  }
 }
 if(!*error) *error = "could not read configuration file";
 free(buffer);
 return nullptr;
}
static strview trim(strview value) {
 while(value.size && blank(*value.data)) {
  ++value.data;
  --value.size;
 }
 while(value.size && blank(value.data[value.size - 1])) --value.size;
 return value;
}
static size_t list_count(const char *text, size_t length) {
 if(!length) return 0;
 size_t count = 1;
 for(size_t i = 0; i < length; ++i) count += text[i] == ',';
 return count;
}
static bool set_list(char ***items, size_t *item_count, strview text, const char **error) {
 free(*items);
 const size_t count = list_count(text.data, text.size);
 *item_count = count;
 *items = nullptr;
 if(!count) return true;
 char **list = malloc(count * sizeof(*list) + text.size + 1U);
 if(!list) return fail(error, "out of memory");
 *items = list;
 char *buffer = (char *)(list + count);
 for(size_t i = 0; i < count; ++i) {
  const strview item = trim(text_split(&text, ','));
  if(!item.size) return fail(error, "list contains an empty entry");
  list[i] = buffer;
  text_copyz(buffer, item);
  buffer += item.size + 1;
 }
 return true;
}
static bool set_filters(config *cfg, strview text, const char **error) {
 cfg->filters = 0;
 if(!text.size) return true;
 while(text.data) {
  const strview item = trim(text_split(&text, ','));
  if(!item.size) return fail(error, "filters contains an empty entry");
  size_t index = 0;
  while(index < filter_count && !text_is(item, filter_names[index])) ++index;
  if(index == filter_count) return fail(error, "filters contains an unknown filter");
  cfg->filters |= 1U << index;
 }
 return true;
}
static bool apply_setting(config *cfg, strview key, strview value, bool quoted, const char **error) {
 static const struct {
  const char *name;
  unsigned int minimum, maximum;
  size_t offset;
 } numbers[] = {
 {"bitrate", opus_min_bps, opus_max_bps, offsetof(config, opus_bitrate)},
 {"search_limit", 1, search_cap, offsetof(config, search_limit)},
 {"playlist_limit", 1, collection_cap, offsetof(config, playlist_limit)},
 {"filter_ramp", 0, 1000, offsetof(config, filter_ramp_ms)},
 {"seek_ramp", 0, 1000, offsetof(config, seek_ramp_ms)},
 {"pause_ramp", 0, 1000, offsetof(config, pause_ramp_ms)},
 };
 for(size_t i = 0; i < _Countof(numbers); ++i) {
  if(!text_is(key, numbers[i].name)) continue;
  uint64_t number;
  if(quoted || !ascii_uint(value.data, value.size, 10, numbers[i].maximum, &number) || number < numbers[i].minimum)
   return fail(error, "numeric setting is missing or out of range");
  *(unsigned int *)((char *)cfg + numbers[i].offset) = (unsigned int)number;
  return true;
 }
 bool *enabled = text_is(key, "oauth") ? &cfg->oauth : text_is(key, "lyrics") ? &cfg->lyrics : nullptr;
 if(enabled) {
  if(!quoted && text_is(value, "true")) *enabled = true;
  else if(!quoted && text_is(value, "false")) *enabled = false;
  else return fail(error, "boolean setting must be true or false");
  return true;
 }
 if(text_is(key, "port")) {
  uint64_t port;
  if(quoted || !ascii_uint(value.data, value.size, 10, 65535, &port) || !port) return fail(error, "port must be between 1 and 65535");
  cfg->port = (uint16_t)port;
  return true;
 }
 if(!quoted) return fail(error, "text settings must be quoted");
 if(text_is(key, "sources")) return set_list(&cfg->sources, &cfg->source_count, value, error);
 if(text_is(key, "clients")) {
  if(!set_list(&cfg->clients, &cfg->client_count, value, error)) return false;
  for(size_t i = 0; i < cfg->client_count; ++i)
   if(strcmp(cfg->clients[i], "visionos") && strcmp(cfg->clients[i], "tv") && strcmp(cfg->clients[i], "cast")) return fail(error, "clients must be visionos, tv or cast");
  return true;
 }
 if(text_is(key, "filters")) return set_filters(cfg, value, error);
 if(text_is(key, "log")) {
  static const char *const levels[] = {[log_debug] = "debug", [log_info] = "info", [log_warn] = "warn", [log_error] = "error"};
  for(size_t i = 0; i < _Countof(levels); ++i)
   if(text_is(value, levels[i])) {
    cfg->log_level = (loglevel)i;
    return true;
   }
  return fail(error, "log must be debug, info, warn or error");
 }
 char **target = text_is(key, "host") ? &cfg->host : text_is(key, "password") ? &cfg->password : text_is(key, "token") ? &cfg->token : nullptr;
 if(target) {
  char *copy = strndup(value.data, value.size);
  if(!copy) return fail(error, "out of memory");
  free(*target);
  *target = copy;
  return true;
 }
 return fail(error, "unknown configuration key");
}
static bool parse_config(config *config, const char *content, size_t length, const char **error) {
 strview rest = {content, length};
 text_take(&rest, "\xEF\xBB\xBF");
 while(rest.size) {
  const strview line = trim(text_split(&rest, '\n'));
  const char *p = line.data, *stop = p + line.size;
  if(p == stop || (stop - p >= 2 && p[0] == '/' && p[1] == '/')) continue;
  const char *key = p;
  while(p < stop && ((*p >= 'a' && *p <= 'z') || *p == '_')) ++p;
  const size_t key_length = (size_t)(p - key);
  while(p < stop && blank(*p)) ++p;
  if(!key_length || p == stop || *p != '=') return fail(error, "configuration lines must be key = value");
  ++p;
  while(p < stop && blank(*p)) ++p;
  bool quoted = p < stop && *p == '"';
  if(quoted) {
   if(stop - p < 2 || stop[-1] != '"' || memchr(p + 1, '"', (size_t)(stop - p - 2))) return fail(error, "unterminated quoted value");
   ++p;
   --stop;
  }
  if(!apply_setting(config, text_view(key, key_length), text_view(p, (size_t)(stop - p)), quoted, error)) return false;
 }
 if((!config->host && !(config->host = strdup("0.0.0.0"))) || (!config->password && !(config->password = strdup("youshallnotpass")))) return fail(error, "out of memory");
 if(!config->password[0]) return fail(error, "password must be set");
 return (config->source_count != SIZE_MAX ||
         set_list(&config->sources, &config->source_count, text_from("youtube,spotify,applemusic,soundcloud,deezer,amazonmusic,audius,bandcamp"), error)) &&
        (config->client_count != SIZE_MAX || set_list(&config->clients, &config->client_count, text_from("visionos,cast,tv"), error));
}
bool config_load(config **out, const char **error) {
 *error = nullptr;
 *out = nullptr;
 config *config = malloc(sizeof(*config));
 if(!config) return fail(error, "out of memory");
 *config = (struct config){.source_count = SIZE_MAX,
                           .client_count = SIZE_MAX,
                           .port = 2777,
                           .opus_bitrate = 128'000,
                           .search_limit = 20,
                           .playlist_limit = 100,
                           .filter_ramp_ms = 250,
                           .seek_ramp_ms = 250,
                           .pause_ramp_ms = 250,
                           .log_level = log_info,
                           .filters = (1U << filter_count) - 1U};
 size_t length;
 char *content = read_config(&length, error);
 defer free(content);
 if(!content || !parse_config(config, content, length, error)) {
  config_free(config);
  return false;
 }
 *out = config;
 return true;
}
static bool write_token(const char *content, size_t length, const char *token, const char **error) {
 const char *end = content + length;
 const char *found = end;
 const char *found_end = end;
 strview rest = {content, length};
 while(rest.size) {
  const strview line = text_split(&rest, '\n');
  strview value = trim(line);
  if(text_take(&value, "token") && (!value.size || blank(*value.data) || *value.data == '=')) {
   found = line.data;
   found_end = line.data + line.size;
  }
 }
 const bool append = found == end;
 const bool separator = append && length && end[-1] != '\n';
 if(length - (size_t)(found_end - found) + sizeof("token=\"\"") - 1U + strlen(token) + append + separator > config_max_bytes)
  return fail(error, "configuration file exceeds 65536 bytes");
 FILE *file = fopen("auxline.conf", "w");
 if(!file) return fail(error, "could not write configuration file");
 fprintf(file, "%.*s%stoken=\"%s\"%.*s%s", (int)(found - content), content, separator ? "\n" : "", token, (int)(end - found_end), found_end, append ? "\n" : "");
 bool failed = ferror(file) != 0;
 failed |= fclose(file) != 0;
 return !failed || fail(error, "could not write configuration file");
}
bool config_set_token(config *config, char *token, const char **error) {
 *error = nullptr;
 free(config->token);
 config->token = token;
 size_t length;
 char *content = read_config(&length, error);
 defer free(content);
 return content && write_token(content, length, token, error);
}
