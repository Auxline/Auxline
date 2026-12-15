// SPDX-License-Identifier: Apache-2.0
#include "search.h"
#include <stddefer.h>
#include "page.h"
#include "shared.h"
#include "catalog-limits.h"
media_result yt_search(sources_host *host, strview query, media_error_view *error) {
 if(!query.size) return error_set(error, result_bad_arg, bad_media_err, "invalid youtube request");
 char url[1600] = "https://www.youtube.com/results?hl=en&search_query=";
 for(size_t i = 0; i < query.size; ++i) {
  const unsigned char c = (unsigned char)query.data[i];
  if(c < 32 || c == 127) return error_set(error, result_bad_arg, bad_media_err, "invalid youtube request");
 }
 size_t pos = strlen(url);
 if(!url_append_encoded(url, sizeof(url), &pos, query)) return error_set(error, result_bad_arg, bad_media_err, "youtube query is too long");
 strview body = {};
 HttpReply *owner = nullptr;
 const sources_http request = {.url = text_from(url), .user_agent = text_from("Mozilla/5.0")};
 media_result status = sources_get(host, &request, &body, &owner, error);
 if(status != result_ok) return status;
 yyjson_doc *doc = yt_extract_page(host, body, "ytInitialData");
 reply_free(owner);
 if(!doc) return error_set(error, media_rejected, bad_media_err, "youtube search data unavailable");
 defer yyjson_doc_free(doc);
 yyjson_val *contents = yyjson_obj_get(yyjson_doc_get_root(doc), "contents");
 yyjson_val *primary = yyjson_obj_get(yyjson_obj_get(contents, "twoColumnSearchResultsRenderer"), "primaryContents");
 yyjson_val *sections = yyjson_obj_get(yyjson_obj_get(primary, "sectionListRenderer"), "contents");
 size_t found = 0;
 char seen[search_cap][11];
 for(size_t i = 0; i < yyjson_arr_size(sections) && found < search_max; ++i) {
  yyjson_val *items = yyjson_obj_get(yyjson_obj_get(yyjson_arr_get(sections, i), "itemSectionRenderer"), "contents");
  for(size_t j = 0; j < yyjson_arr_size(items) && found < search_max; ++j) {
   trackref track;
   char title[1024], author[1024], uri[64];
   yyjson_val *item = yyjson_arr_get(items, j);
   if(!yt_video_renderer(yyjson_obj_get(item, "videoRenderer"), &track, title, author, uri) && !yt_lockup_renderer(yyjson_obj_get(item, "lockupViewModel"), &track, author, uri))
    continue;
   status = yt_add_unique(host, &track, seen, &found, error);
   if(status != result_ok) return status;
  }
 }
 return found ? result_ok : error_set(error, media_unsupported, error_no_matches, "no supported youtube search results");
}
