// SPDX-License-Identifier: Apache-2.0
#include "search.h"
#include "catalog-limits.h"
#include "../../media/fetch/labels.h"
#include "../public-streams.h"
#include "text-pack.h"
#include <stdlib.h>
#include <threads.h>
media_result bc_search_page(strview id, cancel_check cancelled, void *context, yyjson_doc **doc, media_error_view *error) {
 if(!label_valid(id, 512)) return error_bad_media(error, "invalid bandcamp request");
 yyjson_mut_doc *payload = yyjson_mut_doc_new(nullptr);
 if(!payload) return result_oom;
 yyjson_mut_val *object = yyjson_mut_obj(payload);
 char *json = nullptr;
 size_t length = 0;
 if(object && yyjson_mut_obj_add_strn(payload, object, "search_text", id.data, id.size) && yyjson_mut_obj_add_str(payload, object, "search_filter", "t") &&
    yyjson_mut_obj_add_bool(payload, object, "full_page", true)) {
  yyjson_mut_doc_set_root(payload, object);
  json = yyjson_mut_write(payload, 0, &length);
 }
 yyjson_mut_doc_free(payload);
 if(!json) return result_oom;
 media_result status = public_json(text_from("https://bandcamp.com/api/bcsearch_public_api/1/"
                                             "autocomplete_elastic"),
                                   text_from("bandcamp.com"), (strview){json, length}, cancelled, context, nullptr, doc, error);
 free(json);
 return status;
}
typedef struct bc_search_lane {
 bc_search_item *items;
 size_t begin, count, stride;
 cancel_check cancelled;
 void *context;
} bc_search_lane;
static int bc_search_fetch(void *opaque) {
 bc_search_lane *lane = opaque;
 fetch_session session = {};
 for(size_t i = lane->begin; i < lane->count; i += lane->stride) {
  bc_search_item *item = &lane->items[i];
  if(lane->cancelled && lane->cancelled(lane->context)) {
   item->status = result_cancelled;
   continue;
  }
  yyjson_doc *doc = nullptr;
  item->status = bc_details(item->band_id, item->track_id, &session, lane->cancelled, lane->context, &doc, &item->error);
  if(item->status == result_ok && bc_search_parse(item, doc)) {
   char *owner;
   strview *fields[] = {&item->title, &item->author};
   if(!pack_text(&owner, fields, _Countof(fields), false, false)) {
    item->title = item->author = (strview){};
    item->status = result_oom;
   }
  }
  yyjson_doc_free(doc);
 }
 fetch_close(&session);
 return 0;
}
media_result bc_results(results_builder *builder, yyjson_doc *doc, cancel_check cancelled, void *context, media_error_view *error) {
 static constexpr size_t parallel = 8;
 bc_search_item items[search_cap] = {};
 const yyjson_val *results = yyjson_obj_get(yyjson_obj_get(yyjson_doc_get_root(doc), "auto"), "results");
 const size_t count = yyjson_arr_size(results);
 size_t used = 0;
 for(size_t i = 0; i < count && used < search_max; ++i) {
  const yyjson_val *result = yyjson_arr_get(results, i);
  strview host, canonical;
  bool album;
  const uint64_t band = yyjson_get_uint(yyjson_obj_get(result, "band_id"));
  const uint64_t track = yyjson_get_uint(yyjson_obj_get(result, "id"));
  if(!band || !track || !text_is(json_field(result, "type"), "t") || !bc_url(json_field(result, "item_url_path"), &host, &canonical, &album) || album) continue;
  items[used++] = (bc_search_item){.canonical = canonical, .band_id = band, .track_id = track};
 }
 strview *fields[search_cap];
 for(size_t i = 0; i < used; ++i) fields[i] = &items[i].canonical;
 char *owner_canon;
 const bool copied = pack_text(&owner_canon, fields, used, false, false);
 yyjson_doc_free(doc);
 if(!copied) return result_oom;
 const size_t lanes_count = used < parallel ? used : parallel;
 bc_search_lane lanes[parallel] = {};
 thrd_t threads[parallel - 1U];
 size_t started = 0;
 for(size_t i = 0; i < lanes_count; ++i) {
  lanes[i] = (bc_search_lane){.items = items, .begin = i, .count = used, .stride = lanes_count, .cancelled = cancelled, .context = context};
  if(i + 1U == lanes_count || thrd_create(&threads[started], bc_search_fetch, &lanes[i]) != thrd_success) (void)bc_search_fetch(&lanes[i]);
  else ++started;
 }
 for(size_t i = 0; i < started; ++i) thrd_join(threads[i], nullptr);
 size_t resolved = 0;
 media_result status = result_ok, last_error = result_ok;
 media_error_view detail = {};
 for(size_t i = 0; i < used; ++i) {
  bc_search_item *item = &items[i];
  if(status == result_ok) {
   if(item->status == result_cancelled || item->status == result_oom) status = item->status;
   else if(item->status == result_ok) {
    status = bc_search_append(builder, item);
    if(status == result_ok && item->title.size) ++resolved;
   } else {
    last_error = item->status;
    detail = item->error;
   }
  }
  free((void *)item->title.data);
 }
 free(owner_canon);
 if(status == result_ok && !resolved && last_error != result_ok) {
  *error = detail;
  return last_error;
 }
 return status;
}
