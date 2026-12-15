// SPDX-License-Identifier: Apache-2.0
#include "internal.h"
#include <openssl/crypto.h>
#include <stdlib.h>
#include <string.h>
enum phase { conn, tx, receive, ready, failed };
struct ws_client_upgrade {
 http_peer peer;
 size_t head_len, sent;
 char key[25];
 enum phase phase;
 unsigned interim;
 uint8_t storage[];
};
ws_client_upgrade *upgrade_create(webcurl_stream *stream, webcurl_bytes host, webcurl_bytes target, size_t head_capacity, size_t read_capacity) {
 ws_client_upgrade *u = http_peer_create(stream, false, head_capacity, 0, sizeof(*u), read_capacity, head_capacity);
 if(!u) return nullptr;
 if(ws_client_request(host, target, u->key, u->storage, head_capacity, &u->head_len) != wc_ok) {
  upgrade_free(u);
  return nullptr;
 }
 return u;
}
void upgrade_free(ws_client_upgrade *u) {
 if(u) http_peer_free(&u->peer);
}
int upgrade_fd(const ws_client_upgrade *u) { return webcurl_stream_fd(u->peer.stream); }
static webcurl_result fail(ws_client_upgrade *u, webcurl_result r) {
 u->phase = failed;
 return r;
}
webcurl_result upgrade_step(ws_client_upgrade *u) {
 if(!u->peer.stream || u->phase == failed) return wc_invalid;
 if(u->phase == ready) return wc_done;
 if(u->phase == conn) {
  webcurl_result r = stream_progress(u->peer.stream);
  if(r != wc_ok) return web_pending(r) ? r : fail(u, r);
  u->phase = tx;
 }
 if(u->phase == tx) {
  const webcurl_result r = http_send(u->peer.stream, web_bytes(u->storage, u->head_len), &u->sent);
  if(r != wc_done) return web_pending(r) || r == wc_more ? r : fail(u, r);
  u->phase = receive;
 }
 webcurl_bytes body;
 const webcurl_result r = http_events(&u->peer, &body, &u->interim, false, true);
 if(r != wc_headers) return r == wc_more || web_pending(r) ? r : fail(u, r);
 if(!ws_client_handshake(http_get_head(&u->peer.parser), web_bytes(u->key, 24))) return fail(u, wc_invalid);
 u->phase = ready;
 return wc_done;
}
ws_link *upgrade_take(ws_client_upgrade *u, size_t max_message, size_t queue_capacity, size_t read_capacity) {
 return u->phase != ready ? nullptr : http_peer_ws(&u->peer, wc_ws_client, max_message, queue_capacity, read_capacity);
}
