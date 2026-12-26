// SPDX-License-Identifier: Apache-2.0
#include "update.h"
#include "fetch.h"
#include "json.h"
#include "log.h"
#include <string.h>
#include <threads.h>
static httpreply *github(const char *url, const char *type) {
 const strview accept = textfrom(type);
 const fetchreq q = {.url = textfrom(url), .headers = &accept, .nheads = 1};
 httpreply *body = nullptr;
 long code = 0;
 const char *why;
 grab(&q, &body, &code, &why);
 if(code == 200) return body;
 replyfree(body);
 return nullptr;
}
static void newdev(char told[8]) {
 httpreply *body = github("https://api.github.com/repos/Auxline/Auxline/commits/dev", "Accept: application/vnd.github.sha");
 if(!body) return;
 const strview latest = replytext(body);
 const bool fresh = latest.size >= 7 && !begins(latest, gitrev) && !begins(latest, *told ? told : gitrev);
 if(fresh) memcpy(told, latest.data, 7);
 replyfree(body);
 if(fresh) logline(logwarn, "server", "update available · \x1b]8;;https://github.com/Auxline/Auxline/compare/%s...%s\x1b\\%.7s → %s\x1b]8;;\x1b\\", gitrev, told, gitrev, told);
}
static void newtag(unsigned long told[3]) {
 httpreply *body = github("https://api.github.com/repos/Auxline/Auxline/releases/latest", "Accept: application/vnd.github+json");
 if(!body) return;
 jdoc *doc = jsontake(body);
 unsigned long latest[3];
 const char *tag = jstrv(jget(jroot(doc), "tag_name"));
 bool ok = tag && tag[0] == 'v';
 for(size_t i = 0, at = 1; ok && i < 3; ++i) {
  const size_t n = i < 2 ? strcspn(tag + at, ".") : strspn(tag + at, "0123456789");
  ok = asciiuint(tag + at, n, 10, UINT64_MAX, (uint64_t *)&latest[i]);
  at += n + 1;
 }
 jfree(doc);
 if(!ok) return;
 const unsigned long now[3] = {vernum};
 size_t part = 0;
 while(part < 2 && latest[part] == now[part]) ++part;
 if(latest[part] <= now[part] || !memcmp(latest, told, sizeof(latest))) return;
 memcpy(told, latest, sizeof(latest));
 logline(logwarn, "server", "update available · \x1b]8;;https://github.com/Auxline/Auxline/releases/tag/v%lu.%lu.%lu\x1b\\%s → %lu.%lu.%lu\x1b]8;;\x1b\\", latest[0], latest[1],
         latest[2], appver, latest[0], latest[1], latest[2]);
}
static int check(void *) {
 static char told[8];
 static unsigned long toldtag[3];
 if(relflag) newtag(toldtag);
 else newdev(told);
 return 0;
}
void uptick(int64_t now) {
 static int64_t next;
 thrd_t thread;
 if(now < next) return;
 next = now + 1'800'000;
 thrd_create(&thread, check, nullptr);
 thrd_detach(thread);
}
