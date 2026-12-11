// SPDX-License-Identifier: Apache-2.0
#include "connection.h"
#include "outbound-policy.h"
#include <stdatomic.h>
#include <stddef.h>
#include <stddefer.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>
static atomic_uint slots_used;
static bool take_slot(void) {
 unsigned current = atomic_load_explicit(&slots_used, memory_order_relaxed);
 while(current < 1024) {
  if(atomic_compare_exchange_weak_explicit(&slots_used, &current, current + 1U, memory_order_acq_rel, memory_order_relaxed)) return true;
 }
 return false;
}
static void release_slot(void) { atomic_fetch_sub_explicit(&slots_used, 1, memory_order_release); }
typedef struct web_resolution {
 atomic_uint references;
 atomic_bool done;
 webcurl_loop *completion;
 webcurl_url url;
 webcurl_address addresses[16];
 size_t count;
 webcurl_result result;
} web_resolution;
static once_flag tls_once = ONCE_FLAG_INIT;
static struct ssl_ctx_st *tls_context;
static void init_tls(void) { tls_context = tls_client_ctx(); }
struct ssl_ctx_st *web_tls_context(void) {
 call_once(&tls_once, init_tls);
 return tls_context;
}
static web_resolution *web_res_create(const webcurl_url *url) {
 web_resolution *resolution = calloc(1, sizeof(*resolution));
 if(!resolution) {
  release_slot();
  return nullptr;
 }
 atomic_init(&resolution->references, 1);
 atomic_init(&resolution->done, false);
 resolution->url = *url;
 return resolution;
}
webcurl_result web_check_deadline(const media_web_check *check, int64_t deadline) {
 if(check->callback) {
  const webcurl_result result = check->callback(check->context);
  if(result != wc_ok) return result;
 }
 const int64_t now = webcurl_now_ms();
 if(now < 0) return wc_io_error;
 return now >= deadline ? wc_timeout : wc_ok;
}
static void web_res_release(web_resolution *resolution) {
 if(atomic_fetch_sub_explicit(&resolution->references, 1, memory_order_acq_rel) == 1) {
  webcurl_loop_free(resolution->completion);
  free(resolution);
  release_slot();
 }
}
static bool addr_allowed(const webcurl_url *url, const webcurl_address *address) {
 return out_addr_allowed((const struct sockaddr *)&address->address, (size_t)address->length, url->port);
}
static int resolution_main(void *context) {
 web_resolution *resolution = context;
 resolution->result = webcurl_url_resolve(&resolution->url, addr_allowed, resolution->addresses, _Countof(resolution->addresses), &resolution->count);
 atomic_store_explicit(&resolution->done, true, memory_order_release);
 webcurl_loop_wake(resolution->completion);
 web_res_release(resolution);
 return 0;
}
static webcurl_result web_resolve(const media_web_check *check, web_resolution *resolution, int64_t deadline) {
 const webcurl_result initial_check = web_check_deadline(check, deadline);
 if(initial_check != wc_ok) return initial_check;
 webcurl_address address;
 if(out_numeric_addr(&resolution->url, &address)) {
  if(!addr_allowed(&resolution->url, &address)) return wc_invalid;
  resolution->addresses[0] = address;
  resolution->count = 1;
  return web_check_deadline(check, deadline);
 }
 resolution->completion = webcurl_loop_create();
 if(!resolution->completion) return wc_nomem;
 thrd_t thread;
 atomic_fetch_add_explicit(&resolution->references, 1, memory_order_relaxed);
 if(thrd_create(&thread, resolution_main, resolution) != thrd_success) {
  web_res_release(resolution);
  return wc_io_error;
 }
 thrd_detach(thread);
 while(!atomic_load_explicit(&resolution->done, memory_order_acquire)) {
  const webcurl_result checked = web_check_deadline(check, deadline);
  if(checked != wc_ok) return checked;
  const int64_t now = webcurl_now_ms();
  if(now < 0) return wc_io_error;
  webcurl_event event;
  size_t count;
  const webcurl_result waited = webcurl_loop_wait(resolution->completion, &event, 1, &count, deadline - now > 10 ? now + 10 : deadline);
  if(waited != wc_ok && waited != wc_timeout) return waited;
 }
 const webcurl_result checked = web_check_deadline(check, deadline);
 return checked == wc_ok ? resolution->result : checked;
}
static webcurl_result wait_stream(const media_web_check *check, webcurl_stream *stream, webcurl_result interest, int64_t deadline) {
 for(;;) {
  webcurl_result result = web_check_deadline(check, deadline);
  if(result != wc_ok) return result;
  const int64_t now = webcurl_now_ms();
  if(now < 0) return wc_io_error;
  const int64_t until = deadline - now > 50 ? now + 50 : deadline;
  result = webcurl_stream_wait(stream, interest, until);
  if(result != wc_timeout) return result;
 }
}
static webcurl_result web_connect(const media_web_check *check, web_resolution *resolution, struct ssl_ctx_st *tls, int64_t deadline, webcurl_stream **out) {
 *out = nullptr;
 for(size_t index = 0; index < resolution->count; ++index) {
  webcurl_result result = web_check_deadline(check, deadline);
  if(result != wc_ok) return result;
  const webcurl_address *address = &resolution->addresses[index];
  webcurl_stream *stream = stream_connect((const struct sockaddr *)&address->address, address->length, tls, tls ? resolution->url.host : nullptr, &result);
  if(!stream) {
   if(result == wc_nomem) return result;
   continue;
  }
  for(;;) {
   result = web_check_deadline(check, deadline);
   if(result != wc_ok) break;
   result = stream_progress(stream);
   if(result == wc_ok) {
    *out = stream;
    return wc_ok;
   }
   if(result != wc_want_read && result != wc_want_write) break;
   result = wait_stream(check, stream, result, deadline);
   if(result != wc_ok) break;
  }
  stream_free(stream);
  if(result == wc_timeout || result == wc_nomem) return result;
  const webcurl_result checked = web_check_deadline(check, deadline);
  if(checked != wc_ok) return checked;
 }
 return wc_io_error;
}
struct web_transfer {
 web_resolution *resolution;
 webcurl_http_client *client;
 webcurl_loop *loop;
 uint32_t interest;
 bool has_slot;
};
void web_transfer_free(web_transfer *transfer) {
 if(!transfer) return;
 webcurl_loop_free(transfer->loop);
 http_client_free(transfer->client);
 web_transfer_finish(transfer);
 free(transfer);
}
bool web_take_slot(web_transfer *transfer) {
 if(!transfer || transfer->resolution || transfer->has_slot) return false;
 transfer->has_slot = take_slot();
 return transfer->has_slot;
}
void web_transfer_finish(web_transfer *transfer) {
 if(transfer->resolution) {
  web_res_release(transfer->resolution);
  transfer->resolution = nullptr;
 }
 if(transfer->has_slot) {
  release_slot();
  transfer->has_slot = false;
 }
}
bool web_reusable(const web_transfer *transfer) { return transfer && http_client_reusable(transfer->client); }
webcurl_result web_transfer_restart(web_transfer *transfer, const webcurl_request *request, const media_web_check *check, int64_t deadline, bool *busy) {
 *busy = false;
 if(!web_reusable(transfer) || transfer->resolution || transfer->has_slot) return wc_invalid;
 const webcurl_result checked = web_check_deadline(check, deadline);
 if(checked != wc_ok) return checked;
 if(!take_slot()) {
  *busy = true;
  return wc_limit;
 }
 transfer->has_slot = true;
 const webcurl_result result = http_client_begin(transfer->client, request);
 if(result != wc_ok) web_transfer_finish(transfer);
 return result;
}
webcurl_result web_transfer_open(const webcurl_url *url, const webcurl_request *request, bool allow_icy, uint64_t body_limit, const media_web_check *check, int64_t connect_by,
                                 bool *busy, web_transfer **out) {
 *out = nullptr;
 *busy = false;
 webcurl_result result = web_check_deadline(check, connect_by);
 if(result != wc_ok) return result;
 if(!take_slot()) {
  *busy = true;
  return wc_limit;
 }
 web_transfer *transfer = calloc(1, sizeof(*transfer));
 if(!transfer) {
  release_slot();
  return wc_nomem;
 }
 transfer->resolution = web_res_create(url);
 if(!transfer->resolution) {
  free(transfer);
  return wc_nomem;
 }
 defer web_transfer_free(transfer);
 webcurl_stream *stream = nullptr;
 defer stream_free(stream);
 struct ssl_ctx_st *tls = nullptr;
 result = web_resolve(check, transfer->resolution, connect_by);
 if(result != wc_ok) return result;
 if(url->tls) {
  tls = web_tls_context();
  if(!tls) return wc_tls_error;
 }
 result = web_connect(check, transfer->resolution, tls, connect_by, &stream);
 if(result != wc_ok) return result;
 transfer->client = http_client_create(stream, http_max_head, body_limit, http_max_head, 16384);
 stream = nullptr;
 if(!transfer->client) return wc_nomem;
 if(allow_icy) {
  result = client_allow_icy(transfer->client);
  if(result != wc_ok) return result;
 }
 result = http_client_begin(transfer->client, request);
 if(result != wc_ok) return result;
 transfer->loop = webcurl_loop_create();
 if(!transfer->loop) return wc_nomem;
 transfer->interest = wc_readable;
 result = webcurl_loop_add(transfer->loop, http_client_fd(transfer->client), 1, transfer->interest);
 if(result == wc_ok) {
  *out = transfer;
  transfer = nullptr;
 }
 return result;
}
webcurl_result web_transfer_step(web_transfer *transfer, const media_web_check *check, int64_t deadline, webcurl_bytes *body) {
 for(;;) {
  webcurl_result result = web_check_deadline(check, deadline);
  if(result != wc_ok) return result;
  result = http_client_step(transfer->client, body);
  if(result == wc_more) continue;
  if(result != wc_want_read && result != wc_want_write) return result;
  const uint32_t wanted = result == wc_want_read ? wc_readable : wc_writable;
  if(transfer->interest != wanted) {
   result = webcurl_loop_modify(transfer->loop, http_client_fd(transfer->client), 1, wanted);
   if(result != wc_ok) return result;
   transfer->interest = wanted;
  }
  const int64_t now = webcurl_now_ms();
  if(now < 0) return wc_io_error;
  webcurl_event event;
  size_t count;
  result = webcurl_loop_wait(transfer->loop, &event, 1, &count, deadline - now > 50 ? now + 50 : deadline);
  if(result != wc_ok && result != wc_timeout) return result;
 }
}
const webcurl_http_head *web_transfer_head(const web_transfer *transfer) { return http_client_head(transfer->client); }
