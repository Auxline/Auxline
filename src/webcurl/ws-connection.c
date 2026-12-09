// SPDX-License-Identifier: Apache-2.0
#include "grow.h"
#include "internal.h"
#include <openssl/crypto.h>
#include <stdlib.h>
#include <string.h>
struct ws_link {
 webcurl_stream *stream;
 webcurl_ws *parser;
 webcurl_ws_role role;
 uint8_t *queue;
 size_t cap, allocated, head, tail, read_cap, pos, len, retry_len;
 size_t max_message;
 bool closing, peer_closed, failed, read_wants_write;
 webcurl_result write_interest;
 bool pending_control;
 uint8_t control_opcode, control[125];
 size_t control_len;
 uint8_t storage[];
};
ws_link *ws_create_prefed(webcurl_stream *s, webcurl_ws_role role, size_t max_message, size_t queue_capacity, size_t read_capacity, webcurl_bytes initial) {
 ws_link *c = malloc(sizeof(ws_link) + read_capacity);
 if(!c) {
  stream_free(s);
  return nullptr;
 }
 *c = (ws_link){.stream = s, .role = role, .cap = queue_capacity, .read_cap = read_capacity, .max_message = max_message};
 c->parser = webcurl_ws_create(role, max_message);
 if(!c->parser) {
  gateway_ws_free(c);
  return nullptr;
 }
 if(initial.len) {
  memcpy(c->storage, initial.data, initial.len);
  c->len = initial.len;
 }
 return c;
}
void gateway_ws_free(ws_link *c) {
 if(!c) return;
 stream_free(c->stream);
 webcurl_ws_free(c->parser);
 free(c->queue);
 free(c);
}
size_t ws_conn_queued(const ws_link *c) {
 size_t pending = c->pending_control ? c->control_len + (c->role == wc_ws_client ? 6 : 2) : 0;
 return c->tail - c->head + pending;
}
static webcurl_result enqueue(ws_link *c, uint8_t opcode, webcurl_bytes data, bool automatic) {
 if(c->failed || (!automatic && c->closing) || !(opcode == 1 || opcode == 2 || opcode == 8 || opcode == 9 || opcode == 10)) return wc_invalid;
 if((opcode < 8 && data.len > c->max_message) || (opcode >= 8 && data.len > 125)) return wc_limit;
 size_t overhead = 2U + (data.len < 126 ? 0 : data.len <= 65535 ? 2 : 8) + (c->role == wc_ws_client ? 4 : 0);
 if(overhead > c->cap || data.len > c->cap - overhead) return wc_limit;
 size_t need = data.len + overhead;
 size_t used = c->tail - c->head;
 if(need > c->cap - used) return wc_want_write;
 if(need > c->allocated - c->tail) {
  if(c->retry_len) return wc_want_write;
  if(need > c->allocated - used) {
   const size_t allocated = grow_count(c->allocated, used + need, 1024, c->cap);
   uint8_t *queue = malloc(allocated);
   if(!queue) return wc_nomem;
   if(used) memcpy(queue, c->queue + c->head, used);
   free(c->queue);
   c->queue = queue;
   c->allocated = allocated;
  } else {
   memmove(c->queue, c->queue + c->head, used);
  }
  c->head = 0;
  c->tail = used;
 }
 size_t n;
 webcurl_result r = webcurl_ws_frame(c->role, opcode, data, c->queue + c->tail, c->allocated - c->tail, &n);
 if(r != wc_ok) return r;
 c->tail += n;
 if(opcode == 8) c->closing = true;
 return wc_ok;
}
webcurl_result ws_conn_send(ws_link *c, uint8_t opcode, webcurl_bytes data) {
 if(c->failed) return wc_invalid;
 if(c->pending_control) return wc_want_write;
 return enqueue(c, opcode, data, false);
}
static webcurl_result flush_control(ws_link *c) {
 if(!c->pending_control) return wc_ok;
 webcurl_result r = enqueue(c, c->control_opcode, web_bytes(c->control, c->control_len), true);
 if(r == wc_ok) {
  c->pending_control = false;
  c->control_len = 0;
 }
 return r;
}
webcurl_result ws_conn_flush(ws_link *c) {
 if(c->failed) return wc_invalid;
 if(c->read_wants_write) return wc_want_write;
 for(unsigned i = 0; i < 8; ++i) {
  webcurl_result control = flush_control(c);
  if(control != wc_ok && control != wc_want_write) {
   c->failed = true;
   return control;
  }
  if(c->head == c->tail) return c->peer_closed ? wc_done : wc_ok;
  size_t length = c->retry_len ? c->retry_len : c->tail - c->head, n = 0;
  webcurl_result r = webcurl_stream_write(c->stream, web_bytes(c->queue + c->head, length), &n);
  if(r == wc_want_read || r == wc_want_write) {
   c->retry_len = length;
   c->write_interest = r;
   return r;
  }
  if(r != wc_ok || !n || n > length) {
   c->failed = true;
   return r != wc_ok ? r : wc_io_error;
  }
  c->retry_len = 0;
  c->head += n;
  if(c->head == c->tail) c->head = c->tail = 0;
 }
 return wc_more;
}
static webcurl_result automatic(ws_link *c, uint8_t opcode, webcurl_bytes data) {
 webcurl_result r = enqueue(c, opcode, data, true);
 if(r == wc_want_write) {
  c->pending_control = true;
  c->control_opcode = opcode;
  c->control_len = data.len;
  if(data.len) memcpy(c->control, data.data, data.len);
  return wc_ok;
 }
 return r;
}
webcurl_result ws_conn_recv(ws_link *c, webcurl_ws_event *event) {
 if(c->failed) return wc_invalid;
 *event = (webcurl_ws_event){};
 if(c->peer_closed) return wc_done;
 if(c->retry_len && stream_is_tls(c->stream)) return c->write_interest;
 if(c->pending_control) return wc_want_write;
 for(unsigned i = 0; i < 8; ++i) {
  size_t used;
  webcurl_result r = ws_feed_mutable(c->parser, c->storage + c->pos, c->len - c->pos, &used, event);
  c->pos += used;
  if(r == wc_ping || r == wc_close) {
   if(r == wc_close) {
    c->peer_closed = true;
    if(c->closing) return r;
   }
   webcurl_result a = automatic(c, r == wc_ping ? 10 : 8, event->data);
   if(a != wc_ok) {
    c->failed = true;
    return a;
   }
   return r;
  }
  if(r == wc_message || r == wc_pong) return r;
  if(r != wc_more || c->pos != c->len) {
   c->failed = true;
   return r != wc_more ? r : wc_invalid;
  }
  c->pos = c->len = 0;
  r = webcurl_stream_read(c->stream, c->storage, c->read_cap, &c->len);
  c->read_wants_write = r == wc_want_write;
  if(r == wc_want_read || r == wc_want_write) return r;
  if(r != wc_ok) {
   c->failed = true;
   return r;
  }
 }
 return wc_more;
}
