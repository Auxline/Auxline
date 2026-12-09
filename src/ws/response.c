// SPDX-License-Identifier: Apache-2.0
#include "response.h"
#include "request.h"
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>
ws_payload *ws_payload_create(unsigned int status, const char *content_type, const void *body, size_t body_length, bool close_connection, size_t *allocated) {
 const size_t mime_len = strlen(content_type);
 size_t size = sizeof(ws_payload);
 if(ckd_add(&size, size, mime_len) || ckd_add(&size, size, body_length)) return nullptr;
 ws_payload *payload = malloc(size);
 if(!payload) return nullptr;
 payload->status = status;
 payload->close_connection = close_connection;
 memcpy(payload->storage, content_type, mime_len);
 payload->mime = (webcurl_bytes){payload->storage, mime_len};
 uint8_t *cursor = payload->storage + mime_len;
 if(body_length) memcpy(cursor, body, body_length);
 payload->body = (webcurl_bytes){body_length == 0 ? nullptr : cursor, body_length};
 if(allocated) *allocated = size;
 return payload;
}
