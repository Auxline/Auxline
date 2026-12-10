// SPDX-License-Identifier: Apache-2.0
#include "webm-state.h"
#include <string.h>
mediastatus webm_read_header(WebmDemuxer *d, unsigned *max_size) {
 ebml_element header = {};
 mediastatus status = webm_element(d, d->size, &header);
 if(status != media_ok) return status;
 if(header.id != UINT32_C(0x1a45dfa3) || header.unknown) return invalid_media;
 if(header.end - header.data > 4U * 1024U * 1024U) return no_source;
 enum { version, read_version, id_limit, size_limit, doc_version, doc_read, doc_name };
 uint64_t values[] = {1, 1, 4, 8, 1, 1};
 unsigned seen = 0;
 size_t budget = 4096;
 while(d->position < header.end) {
  ebml_element child = {};
  if(!budget--) return invalid_media;
  status = webm_element(d, header.end, &child);
  if(status != media_ok) return status;
  if(child.unknown) return invalid_media;
  unsigned field;
  switch(child.id) {
  case UINT32_C(0x4286): field = version; break;
  case UINT32_C(0x42f7): field = read_version; break;
  case UINT32_C(0x42f2): field = id_limit; break;
  case UINT32_C(0x42f3): field = size_limit; break;
  case UINT32_C(0x4287): field = doc_version; break;
  case UINT32_C(0x4285): field = doc_read; break;
  case UINT32_C(0x4282): field = doc_name; break;
  default: field = UINT_MAX; break;
  }
  if(field != UINT_MAX) {
   if(seen & (1U << field)) return invalid_media;
   seen |= 1U << field;
   if(field == doc_name) {
    uint8_t name[9];
    size_t count = (size_t)(child.end - child.data);
    if(!count) return invalid_media;
    if(count > sizeof(name)) count = sizeof(name);
    status = webm_cursor_read(d, name, count, child.end);
    if(status != media_ok) return status;
    const uint8_t *end = memchr(name, 0, count);
    const size_t length = end ? (size_t)(end - name) : count;
    if(length != 4 || memcmp(name, "webm", 4)) return no_source;
    d->is_webm = true;
    if(!max_size) return media_ok;
   } else {
    const uint64_t fallback = values[field];
    status = webm_int_default(d, &child, fallback, &values[field]);
    if(status != media_ok) return status;
    if((field == doc_version || field == doc_read) && !values[field]) return invalid_media;
   }
  }
  status = webm_cursor_seek(d, child.end);
  if(status != media_ok) return status;
 }
 if(!(seen & (1U << doc_name)) || !values[version] || values[read_version] != 1 || values[read_version] > values[version] || values[id_limit] != 4 || !values[size_limit] ||
    values[size_limit] > 8 || values[doc_read] > values[doc_version])
  return invalid_media;
 if(values[doc_read] > 4) return no_source;
 *max_size = (unsigned)values[size_limit];
 return media_ok;
}
