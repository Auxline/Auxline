// SPDX-License-Identifier: Apache-2.0
#include "update.h"
#include "fetch.h"
#include "json.h"
#include "log.h"
#include <stdio.h>
#include <string.h>
#include <threads.h>
static httpreply *github(const char *url, const char *type) {
 const strview accept = textfrom(type);
 const fetchreq q = {.url = textfrom(url), .headers = &accept, .headercount = 1};
 httpreply *body = nullptr;
 long code = 0;
 const char *why;
 if(grab(&q, &body, &code, &why) != mediaok) return nullptr;
 if(code == 200) return body;
 replyfree(body);
 return nullptr;
}
static void newdev(char told[8]) {
 httpreply *body = github("https://api.github.com/repos/Auxline/Auxline/commits/dev", "Accept: application/vnd.github.sha");
 if(!body) return;
 const strview latest = replytext(body);
 const bool fresh = latest.size >= 7 && !textstarts(latest, git_rev) && !textstarts(latest, *told ? told : git_rev);
 if(fresh) memcpy(told, latest.data, 7);
 replyfree(body);
 if(fresh) logline(logwarn, "server", "update available · \x1b]8;;https://github.com/Auxline/Auxline/compare/%s...%s\x1b\\%.7s → %s\x1b]8;;\x1b\\", git_rev, told, git_rev, told);
}
static void newtag(unsigned long told[3]) {
 httpreply *body = github("https://api.github.com/repos/Auxline/Auxline/releases/latest", "Accept: application/vnd.github+json");
 if(!body) return;
 yyjson_doc *doc = jsontake(body);
 unsigned long latest[3];
 const char *tag = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(doc), "tag_name"));
 const bool ok = tag && sscanf(tag, "v%lu.%lu.%lu", &latest[0], &latest[1], &latest[2]) == 3;
 yyjson_doc_free(doc);
 if(!ok) return;
 const unsigned long now[3] = {version_major, version_minor, version_patch};
 size_t part = 0;
 while(part < 2 && latest[part] == now[part]) ++part;
 if(latest[part] <= now[part] || !memcmp(latest, told, sizeof(latest))) return;
 memcpy(told, latest, sizeof(latest));
 logline(logwarn, "server", "update available · \x1b]8;;https://github.com/Auxline/Auxline/releases/tag/v%lu.%lu.%lu\x1b\\%s → %lu.%lu.%lu\x1b]8;;\x1b\\", latest[0], latest[1],
         latest[2], appver, latest[0], latest[1], latest[2]);
}
static int check(void *) {
 char told[8] = "";
 unsigned long toldtag[3] = {};
 for(;;) {
  if(relflag) newtag(toldtag);
  else newdev(told);
  thrd_sleep(&(struct timespec){.tv_sec = 1800}, nullptr);
 }
}
void updatecheck(void) {
 thrd_t thread;
 if(thrd_create(&thread, check, nullptr) != thrd_success) return;
 thrd_detach(thread);
}
