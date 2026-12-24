// SPDX-License-Identifier: Apache-2.0
#include "audio.h"
#include "fxnames.h"
#include "text.h"
#include "config.h"
#include <arpa/inet.h>
#include <endian.h>
#include <errno.h>
#include <stdio.h>
enum { most = 65536 };
static char text[most];
static bool fail(const char **error, const char *message) {
 *error = message;
 return false;
}
static size_t readfile(char *out) {
 FILE *file = fopen("auxline.conf", "r");
 if(!file) return errno == ENOENT ? 0 : most;
 const size_t size = fread(out, 1, most - 1, file);
 const bool bad = ferror(file);
 fclose(file);
 return bad ? most : size;
}
static bool setfilters(config *c, strview list, const char **error) {
 c->filters = 0;
 while(list.size) {
  const strview name = texttrim(textsplit(&list, ','));
  size_t i = 0;
  while(i < filtercount && !textis(name, filternames[i])) ++i;
  if(i == filtercount) return fail(error, "unknown filter in auxline.conf");
  c->filters |= 1U << i;
 }
 return true;
}
static bool number(strview value, unsigned min, unsigned max, unsigned *out, const char **error) {
 uint64_t n;
 if(!asciiuint(value.data, value.size, 10, max, &n) || n < min) return fail(error, "number out of range in auxline.conf");
 *out = (unsigned)n;
 return true;
}
static bool flag(strview value, bool *out, const char **error) {
 *out = textis(value, "true");
 return *out || textis(value, "false") || fail(error, "expected true or false in auxline.conf");
}
static bool setblock(config *c, strview value, const char **error) {
 if(!value.size) return true;
 char ip[INET6_ADDRSTRLEN];
 struct in6_addr a;
 uint64_t bits;
 const strview first = textsplit(&value, '/');
 snprintf(ip, sizeof(ip), "%.*s", (int)first.size, first.data);
 if(inet_pton(AF_INET6, ip, &a) != 1 || !asciiuint(value.data, value.size, 10, 63, &bits)) return fail(error, "ipv6 must be a block bigger than /64");
 memcpy(&c->net, &a, 8);
 c->net = be64toh(c->net);
 c->nets = UINT64_MAX >> bits;
 return true;
}
static bool set(config *c, strview key, strview value, const char **error) {
 static const char *const levels[] = {"debug", "info", "warn", "error"}, *const keys[] = {"host", "password", "playback", "sources", "clients", "token", "arl", "dzkey"};
 for(size_t i = 0; i < _Countof(keys); ++i)
  if(textis(key, keys[i])) return ((const char **)c)[i] = value.data, true;
 static const char *const nums[] = {"port", "search_limit", "playlist_limit", "bitrate", "filter_ramp", "seek_ramp", "pause_ramp"}, *const flags[] = {"http", "oauth", "lyrics"};
 static const unsigned ranges[][2] = {{1, 65535}, {1, 50}, {1, 300}, {32000, opusbps}, {0, 1000}, {0, 1000}, {0, 1000}};
 for(size_t i = 0; i < _Countof(nums); ++i)
  if(textis(key, nums[i])) return number(value, ranges[i][0], ranges[i][1], &c->port + i, error);
 for(size_t i = 0; i < _Countof(flags); ++i)
  if(textis(key, flags[i])) return flag(value, &c->http + i, error);
 if(textis(key, "ipv6")) return setblock(c, value, error);
 if(textis(key, "filters")) return setfilters(c, value, error);
 if(!textis(key, "log")) return fail(error, "unknown setting in auxline.conf");
 for(size_t i = 0; i < _Countof(levels); ++i)
  if(textis(value, levels[i])) return c->level = (loglevel)i, true;
 return fail(error, "log must be debug, info, warn or error");
}
bool readconf(config *c, const char **error) {
 *c = (config){.host = "0.0.0.0",
               .password = "youshallnotpass",
               .sources = "youtube,spotify,applemusic,soundcloud,deezer,amazonmusic,bandcamp",
               .clients = "visionos,cast,tv",
               .token = "",
               .port = 2777,
               .opusbitrate = 128000,
               .searchlimit = 20,
               .listlimit = 100,
               .filterramp = 250,
               .seekramp = 250,
               .pauseramp = 250,
               .filters = (1U << filtercount) - 1,
               .level = loginfo};
 strview rest = {text, readfile(text)};
 if(rest.size == most) return fail(error, "could not read auxline.conf");
 while(rest.size) {
  strview value = texttrim(textsplit(&rest, '\n'));
  if(!value.size || textstarts(value, "//")) continue;
  const strview key = texttrim(textsplit(&value, '='));
  value = texttrim(value);
  if(value.size > 1 && *value.data == '"' && value.data[value.size - 1] == '"') value = (strview){value.data + 1, value.size - 2};
  if(!value.data) return fail(error, "lines in auxline.conf must be key = value");
  text[value.data - text + (ptrdiff_t)value.size] = 0;
  if(!set(c, key, value, error)) return false;
 }
 return true;
}
bool savetoken(const char *token) {
 char old[most];
 strview rest = {old, readfile(old)};
 FILE *file = fopen("auxline.conf", "w");
 if(!file) return false;
 while(rest.size) {
  const strview line = textsplit(&rest, '\n');
  if(!textstarts(line, "token")) fprintf(file, "%.*s\n", (int)line.size, line.data);
 }
 fprintf(file, "token=\"%s\"\n", token);
 return !fclose(file);
}
