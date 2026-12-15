// SPDX-License-Identifier: Apache-2.0
#include "internal.h"
#include "http-syntax.h"
#include <openssl/crypto.h>
#include <string.h>
webcurl_result ws_client_request(webcurl_bytes host, webcurl_bytes target, char key[25], uint8_t *out, size_t cap, size_t *written) {
 *written = 0;
 if(!host.data || !host.len) return wc_invalid;
 if(!ws_client_key(key)) return wc_io_error;
 const webcurl_field fields[] = {{web_literal("Host"), host},
                                 {web_literal("Upgrade"), web_literal("websocket")},
                                 {web_literal("Connection"), web_literal("Upgrade")},
                                 {web_literal("Sec-WebSocket-Key"), {(const uint8_t *)key, 24}},
                                 {web_literal("Sec-WebSocket-Version"), web_literal("13")}};
 return webcurl_http_format(true, web_literal("GET"), target, 0, (webcurl_bytes){}, fields, _Countof(fields), nullptr, 0, false, 0, out, cap, written);
}
static bool offered(const webcurl_http_head *h, webcurl_bytes protocol) {
 if(!protocol.len) return true;
 for(size_t i = 0; i < h->field_count; ++i) {
  const webcurl_field field = h->fields[i];
  if(!web_ci(field.name, "Sec-WebSocket-Protocol")) continue;
  webcurl_bytes list = field.value;
  while(list.len) {
   const webcurl_bytes item = http_next_item(&list);
   if(web_equal(item, protocol)) return true;
  }
 }
 return false;
}
webcurl_result ws_server_reply(const webcurl_http_head *h, webcurl_bytes protocol, uint8_t *out, size_t cap, size_t *written) {
 *written = 0;
 char accept[29];
 if((protocol.len && !http_token(protocol)) || !ws_server_handshake(h, accept) || !offered(h, protocol)) return wc_invalid;
 webcurl_field fields[4] = {
 {web_literal("Upgrade"), web_literal("websocket")}, {web_literal("Connection"), web_literal("Upgrade")}, {web_literal("Sec-WebSocket-Accept"), {(const uint8_t *)accept, 28}}};
 size_t count = 3;
 if(protocol.len) fields[count++] = (webcurl_field){web_literal("Sec-WebSocket-Protocol"), protocol};
 return webcurl_http_format(false, (webcurl_bytes){}, (webcurl_bytes){}, 101, web_literal("Switching Protocols"), fields, count, nullptr, 0, false, 0, out, cap, written);
}
