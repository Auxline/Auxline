// SPDX-License-Identifier: Apache-2.0
#include "request.h"
#include "form.h"
#include <string.h>
bool req_text_init(const webcurl_http_head *head, ws_req_text *text) {
 const webcurl_bytes target = head->target;
 if(!head->method.len || head->method.len > 16 || !target.len || target.len >= sizeof(text->path) || target.data[0] != '/') return false;
 const uint8_t *question = memchr(target.data, '?', target.len);
 const size_t path_end = !question ? target.len : (size_t)(question - target.data);
 if(!url_decode((strview){(const char *)target.data, path_end}, text->path, sizeof(text->path) - 1U, &text->path_length, true, false)) return false;
 text->path[text->path_length] = '\0';
 text->query_length = !question ? 0 : target.len - path_end - 1U;
 text->query = text->query_length != 0 ? (const char *)(question + 1) : "";
 return true;
}
void ws_req_view(ws_req *request, const webcurl_http_head *head, const ws_req_text *text, const uint8_t *body, size_t body_length) {
 *request = (ws_req){
 .method = (const char *)head->method.data,
 .method_length = head->method.len,
 .path = text->path,
 .path_length = text->path_length,
 .query = text->query,
 .query_length = text->query_length,
 .body = body,
 .body_length = body_length,
 .head = head,
 };
}
const char *ws_req_header(const ws_req *request, const char *name, size_t name_length, size_t *value_length) {
 *value_length = 0;
 const webcurl_http_head *head = request->head;
 for(size_t index = 0; index < head->field_count; ++index) {
  if(!ws_name_equal(head->fields[index].name, name, name_length)) continue;
  const webcurl_bytes value = head->fields[index].value;
  if(!value.len) return nullptr;
  *value_length = value.len;
  return (const char *)value.data;
 }
 return nullptr;
}
