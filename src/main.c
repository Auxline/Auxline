// SPDX-License-Identifier: Apache-2.0
#include "service/service.h"
#define grey "\x1b[38;2;120;133;150m"
loglevel logleast= loginfo;
logtime logms(i64 ms) {
 logtime out;
 if(ms < 1000) snprintf(out.text, sizeof(out.text), "%ldms", ms);
 else snprintf(out.text, sizeof(out.text), "%.1fs", (double)ms / 1000);
 return out;
}
void logline(loglevel level, const char *category, const char *format, ...) {
 static const char *const marks[]= {grey "·", "\x1b[32m⦁", "\x1b[33m▲", "\x1b[31m×"};
 if(level < logleast) return;
 static const char *const names[][2]= {{"soundcloud", "scloud"}, {"applemusic", "apple"}, {"amazonmusic", "amazon"}};
 for(uz i= 0; i < countof(names); ++i)
  if(!strcmp(category, names[i][0])) category= names[i][1];
 const stime now= wallms() / 1000;
 struct tm t;
 localt(&now, &t);
 char line[2048];
 const int size= snprintf(line, sizeof(line), " \x1b[90m%02d:%02d:%02d\x1b[0m  %s\x1b[0m  %s%-7s\x1b[0m  %s", t.hour, t.min, t.sec, marks[level],
                          level == logdebug ? grey : "\x1b[37m", category, level == logdebug ? grey : "");
 vlist args;
 vstart(args, format);
 const int body= vsnprintf(line + size, sizeof(line) - (uz)size, format, args);
 vend(args);
 uz n= (uz)size + (uz)body;
 if(n > sizeof(line) - 5) n= sizeof(line) - 5;
 memcpy(line + n, "\x1b[0m\n", 5);
 write(1, line, n + 5);
}
enum { most= 65536 };
static char text[most];
static bool fail(const char **error, const char *message) {
 *error= message;
 return false;
}
static uz readfile(char *out) {
 const int file= open("auxline.conf", ordonly);
 if(file < 0) return 0;
 const iz size= read(file, out, most - 1);
 close(file);
 return (uz)size;
}
static bool setflt(config *c, strview list, const char **error) {
 c->filters= 0;
 while(list.size) {
  const strview name= texttrim(textsplit(&list, ','));
  uz i= 0;
  while(i < nflt && !textis(name, fltnames[i])) ++i;
  if(i == nflt) return fail(error, "unknown filter in auxline.conf");
  c->filters|= 1U << i;
 }
 return true;
}
static bool number(strview value, unsigned max, unsigned *out, const char **error) {
 u64 n;
 if(!asciiuint(value.data, value.size, 10, max, &n) || (max == opusbps && n < 32000)) return fail(error, "number out of range in auxline.conf");
 *out= (unsigned)n;
 return true;
}
static void setblock(config *c, strview value) {
 char ip[ip6len];
 struct ip6 a= {};
 u64 bits= 64;
 const strview first= textsplit(&value, '/');
 snprintf(ip, sizeof(ip), "%.*s", (int)first.size, first.data);
 pton(af6, ip, &a);
 asciiuint(value.data, value.size, 10, 64, &bits);
 memcpy(&c->net, &a, 8);
 c->net= bswap(c->net);
 c->nets= u64max >> 1 >> (bits - 1);
 if(first.size && !c->net) logline(logwarn, "config", "ipv6 broken · using ipv4");
}
static bool set(config *c, strview key, strview value, const char **error) {
 static const char *const levels[]= {"debug", "info", "warn", "error"}, *const keys[]= {"host", "password", "playback", "sources", "clients", "token", "arl", "dzkey"};
 for(uz i= 0; i < countof(keys); ++i)
  if(textis(key, keys[i])) return ((const char **)c)[i]= value.data, true;
 static const char *const nums[]= {"port", "search", "playlist", "bitrate", "fade"}, *const flags[]= {"oauth", "lyrics"};
 static const unsigned caps[]= {65535, 100, -1U, opusbps, -1U};
 for(uz i= 0; i < countof(nums); ++i)
  if(textis(key, nums[i])) return number(value, caps[i], &c->port + i, error);
 for(uz i= 0; i < countof(flags); ++i)
  if(textis(key, flags[i])) return (&c->oauth)[i]= textis(value, "true"), true;
 if(textis(key, "ipv6")) return setblock(c, value), true;
 if(textis(key, "filters")) return setflt(c, value, error);
 if(!textis(key, "log")) return fail(error, "unknown setting in auxline.conf");
 for(uz i= 0; i < countof(levels); ++i)
  if(textis(value, levels[i])) return c->level= (loglevel)i, true;
 return fail(error, "log must be debug, info, warn or error");
}
static bool readconf(config *c, const char **error) {
 *c= (config){.host= "0.0.0.0",
              .password= "youshallnotpass",
              .sources= "youtube,spotify,applemusic,soundcloud,deezer,amazonmusic,bandcamp",
              .clients= "visionos,cast,tv",
              .token= "",
              .playback= "",
              .arl= "",
              .dzkey= "",
              .port= 2777,
              .bitrate= 128000,
              .searchlimit= 20,
              .listlimit= 500,
              .fade= 250,
              .filters= (1U << nflt) - 1,
              .level= loginfo};
 strview rest= {text, readfile(text)};
 while(rest.size) {
  strview value= texttrim(textsplit(&rest, '\n'));
  if(!value.size || begins(value, "//")) continue;
  const strview key= texttrim(textsplit(&value, '='));
  value= texttrim(value);
  if(value.size > 1 && *value.data == '"' && value.data[value.size - 1] == '"') value= (strview){value.data + 1, value.size - 2};
  if(!value.data) return fail(error, "lines in auxline.conf must be key = value");
  text[value.data - text + (ptrdiff_t)value.size]= 0;
  if(!set(c, key, value, error)) return false;
 }
 return true;
}
static bool savetoken(const char *token) {
 char old[most];
 strview rest= {old, readfile(old)};
 const int file= open("auxline.conf", owronly | ocreat | otrunc, 0o644);
 if(file < 0) return false;
 while(rest.size) {
  const strview line= textsplit(&rest, '\n');
  if(!begins(line, "token")) write(file, line.data, line.size), write(file, "\n", 1);
 }
 write(file, "token=", 6), write(file, token, strlen(token)), write(file, "\n", 1);
 close(file);
 return true;
}
static wsserver *server;
static void quit(int) { servstop(server); }
int main(void) {
 static config config;
 const char *error;
 if(!readconf(&config, &error)) {
  logline(logerror, "config", "%s", error);
  return 2;
 }
 logleast= config.level;
 if(!*text) logline(logwarn, "config", "auxline.conf missing · using defaults");
 signal(SIGPIPE, (void (*)(int))1);
 struct rlimit files;
 getrlimit(maxfiles, &files);
 files.cur= files.max;
 setrlimit(maxfiles, &files);
 if(config.oauth && !*config.token) {
  config.token= ytlogin();
  if(!config.token) return 1;
  if(savetoken(config.token)) logline(loginfo, "youtube", "token saved to auxline.conf");
  else logline(logerror, "youtube", "token save failed, paste manually: %s", config.token);
 }
 Service *service= svcnew(&config, &error);
 if(!service) {
  logline(logerror, "server", "startup failed · %s · %s:%u", error, config.host, config.port);
  return 1;
 }
 server= service->server;
 signal(SIGINT, quit);
 signal(SIGTERM, quit);
 char version[16]= appver, clients[64]= "";
 strview names[srcslen];
 if(!relflag) snprintf(version, sizeof(version), "dev (%.7s)", gitrev);
 logline(loginfo, "server", "auxline %s · listening on %s:%u", version, config.host, config.port);
 logline(loginfo, "server", "sources %zu · filters %d · lyrics %s", catnames(names), __builtin_popcount(config.filters), config.lyrics ? "on" : "off");
 if(strstr(config.sources, "youtube")) {
  strview rest= textfrom(config.clients);
  for(uz i= 0, n= 0; i < 3 && rest.size; ++i) {
   const strview name= texttrim(textsplit(&rest, ','));
   n+= (uz)snprintf(clients + n, sizeof(clients) - n, "%s%.*s", i ? " → " : "", (int)name.size, name.data);
  }
  logline(loginfo, "youtube", "clients %s · oauth %s", clients, config.oauth ? "on" : "off");
 }
 if(dzcount && *config.dzkey) logline(loginfo, "deezer", "direct · %zu account%s", dzcount, dzcount == 1 ? "" : "s");
 servrun(server);
 const i64 begun= monoms();
 svcfree(service);
 logline(loginfo, "server", "stopped · %s", logms(monoms() - begun).text);
}
