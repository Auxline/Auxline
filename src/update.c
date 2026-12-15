// SPDX-License-Identifier: Apache-2.0
#include "update.h"
#include "fetch.h"
#include "json.h"
#include "log/log.h"
#include <stdio.h>
#include <string.h>
#include <threads.h>
static constexpr char revision[] = git_rev;
static HttpReply *github(strview url, strview accept) {
 const fetch_request request = {.url = url, .allowed_host = {"api.github.com", 14}, .headers = &accept, .header_count = 1, .response_limit = 65536};
 HttpReply *body = nullptr;
 long code = 0;
 media_error_view error = {};
 if(sources_fetch(&request, &body, &code, &error) != result_ok) {
  log_line(log_warn, "server", "update check failed · %.*s", (int)error.detail.size, error.detail.data);
  return nullptr;
 }
 if(code == 200) return body;
 log_line(log_warn, "server", "update check failed · http %ld", code);
 reply_free(body);
 return nullptr;
}
static void check_once(char announced[8]) {
 HttpReply *body = github(text_from("https://api.github.com/repos/Auxline/Auxline/commits/dev"), (strview){"Accept: application/vnd.github.sha", 34});
 if(!body) return;
 const char *latest = (const char *)reply_data(body);
 const bool fresh = reply_size(body) >= sizeof(revision) - 1U && memcmp(latest, revision, sizeof(revision) - 1U) && memcmp(announced, latest, 7) != 0;
 if(fresh) memcpy(announced, latest, 7);
 reply_free(body);
 if(fresh)
  log_line(log_warn, "server", "update available · \x1b]8;;https://github.com/Auxline/Auxline/compare/%s...%s\x1b\\%.7s → %s\x1b]8;;\x1b\\", revision, announced, revision,
           announced);
}
static void check_release(unsigned long announced[3]) {
 HttpReply *body = github(text_from("https://api.github.com/repos/Auxline/Auxline/releases/latest"), (strview){"Accept: application/vnd.github+json", 35});
 if(!body) return;
 yyjson_doc *document = json_parse(reply_text(body));
 unsigned long latest[3];
 const char *tag = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(document), "tag_name"));
 const bool parsed = tag && sscanf(tag, "v%lu.%lu.%lu", &latest[0], &latest[1], &latest[2]) == 3;
 yyjson_doc_free(document);
 reply_free(body);
 if(!parsed) return;
 const unsigned long current[3] = {version_major, version_minor, version_patch};
 size_t part = 0;
 while(part < 2 && latest[part] == current[part]) ++part;
 if(latest[part] <= current[part] || !memcmp(latest, announced, sizeof(latest))) return;
 memcpy(announced, latest, sizeof(latest));
 log_line(log_warn, "server", "update available · \x1b]8;;https://github.com/Auxline/Auxline/releases/tag/v%lu.%lu.%lu\x1b\\%s → %lu.%lu.%lu\x1b]8;;\x1b\\", latest[0], latest[1],
          latest[2], appver, latest[0], latest[1], latest[2]);
}
static int check(void *) {
 char announced[8] = "";
 unsigned long announced_release[3] = {};
 for(;;) {
  if(relflag) check_release(announced_release);
  else check_once(announced);
  thrd_sleep(&(struct timespec){.tv_sec = 1800}, nullptr);
 }
}
void update_check(void) {
 thrd_t thread;
 if(thrd_create(&thread, check, nullptr) != thrd_success) return;
 thrd_detach(thread);
}
