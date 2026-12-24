// SPDX-License-Identifier: Apache-2.0
#include "clock.h"
#include "config.h"
#include "log.h"
#include "media/fetch/catalog.h"
#include "service/service.h"
#include "sources/youtube/youtube.h"
#include "update.h"
#include <signal.h>
#include <stdio.h>
#include <sys/resource.h>
static wsserver *server;
static void quit(int) { serverstop(server); }
int main(void) {
 static config config;
 const char *error;
 if(!readconf(&config, &error)) {
  logline(logerror, "config", "%s", error);
  return 2;
 }
 logleast = config.level;
 signal(SIGPIPE, SIG_IGN);
 struct rlimit files;
 getrlimit(RLIMIT_NOFILE, &files);
 files.rlim_cur = files.rlim_max;
 setrlimit(RLIMIT_NOFILE, &files);
 if(config.oauth && !*config.token) {
  config.token = ytlogin();
  if(!config.token) return 1;
  if(savetoken(config.token)) logline(loginfo, "youtube", "token saved to auxline.conf");
  else logline(logerror, "youtube", "token save failed, paste manually: %s", config.token);
 }
 Service *service = servicenew(&config, &error);
 if(!service) {
  logline(logerror, "server", "startup failed · %s · %s:%u", error, config.host, config.port);
  return 1;
 }
 server = service->server;
 signal(SIGINT, quit);
 signal(SIGTERM, quit);
 char version[16] = appver, clients[64] = "";
 strview names[sourceslen];
 if(!relflag) snprintf(version, sizeof(version), "dev (%.7s)", gitrev);
 logline(loginfo, "server", "auxline %s · listening on %s:%u", version, config.host, config.port);
 logline(loginfo, "server", "sources %zu · filters %d · lyrics %s", catalognames(names), __builtin_popcount(config.filters), config.lyrics ? "on" : "off");
 if(strstr(config.sources, "youtube")) {
  strview rest = textfrom(config.clients);
  for(size_t i = 0, n = 0; i < 3 && rest.size; ++i) {
   const strview name = texttrim(textsplit(&rest, ','));
   n += (size_t)snprintf(clients + n, sizeof(clients) - n, "%s%.*s", i ? " → " : "", (int)name.size, name.data);
  }
  logline(loginfo, "youtube", "clients %s · oauth %s", clients, config.oauth ? "on" : "off");
 }
 size_t accounts = 0;
 for(strview rest = textfrom(config.arl); rest.size && accounts < 8;) accounts += textsplit(&rest, ',').size != 0;
 if(accounts && *config.dzkey) logline(loginfo, "deezer", "direct · %zu account%s", accounts, accounts == 1 ? "" : "s");
 updatecheck();
 serverrun(server);
 const int64_t begun = mono_ms();
 servicefree(service);
 logline(loginfo, "server", "stopped · %s", log_ms(mono_ms() - begun).text);
 return 0;
}
