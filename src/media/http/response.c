// SPDX-License-Identifier: Apache-2.0
#include "response.h"
#include "grow.h"
#include <stdlib.h>
#include <string.h>
[[nodiscard]] HttpReply *reply_create(size_t body_limit) {
 HttpReply *response = calloc(1, sizeof(*response));
 if(!response) return nullptr;
 response->body_limit = body_limit;
 return response;
}
http_reply_status reply_append_sized(HttpReply *response, const void *data, size_t size, size_t hint) {
 if(!response) return reply_bad_arg;
 if(!size) return http_reply_ok;
 if(response->size > response->body_limit || size > response->body_limit - response->size) return reply_body_limit;
 const size_t required = response->size + size;
 if(required > response->capacity) {
  const size_t initial = hint >= required && hint <= response->body_limit ? hint : 4096;
  uint8_t *replacement = grow_array(response->data, &response->capacity, required, initial, response->body_limit, 1);
  if(!replacement) return reply_nomem;
  response->data = replacement;
 }
 memcpy(response->data + response->size, data, size);
 response->size = required;
 return http_reply_ok;
}
strview reply_text(const HttpReply *response) { return text_view((const char *)response->data, response->size); }
void reply_free(HttpReply *response) {
 if(!response) return;
 free(response->data);
 free(response);
}
