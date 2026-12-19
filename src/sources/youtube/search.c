// SPDX-License-Identifier: Apache-2.0
#include "shared.h"
#include <stddefer.h>
#include "catalog-limits.h"
media_result yt_search(sources_host *host, strview query, media_error_view *error) {
 if(!query.size) return error_set(error, result_bad_arg, bad_media_err, "invalid youtube request");
 yyjson_doc *doc = nullptr;
 media_result status = yt_innertube(host, yt_embedded, "search", "query", query, "EgIQAQ==", (strview){}, &doc, error);
 if(status != result_ok) return status;
 defer yyjson_doc_free(doc);
 yyjson_val *contents = yyjson_obj_get(yyjson_doc_get_root(doc), "contents");
 yyjson_val *sections = yyjson_obj_get(yyjson_obj_get(contents, "sectionListRenderer"), "contents");
 size_t found = 0;
 char seen[search_cap][11];
 for(size_t i = 0; i < yyjson_arr_size(sections) && found < search_max; ++i) {
  yyjson_val *items = yyjson_obj_get(yyjson_obj_get(yyjson_arr_get(sections, i), "itemSectionRenderer"), "contents");
  for(size_t j = 0; j < yyjson_arr_size(items) && found < search_max; ++j) {
   trackref track;
   char title[1024], author[1024], uri[64];
   yyjson_val *item = yyjson_arr_get(items, j);
   if(!yt_video_renderer(yyjson_obj_get(item, "compactVideoRenderer"), &track, title, author, uri)) continue;
   status = yt_add_unique(host, &track, seen, &found, error);
   if(status != result_ok) return status;
  }
 }
 return found ? result_ok : error_set(error, media_unsupported, error_no_matches, "no supported youtube search results");
}
