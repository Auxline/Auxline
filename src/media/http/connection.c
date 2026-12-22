// SPDX-License-Identifier: Apache-2.0
#include "connection.h"
#include "policy.h"
#include <stdatomic.h>
#include <stddef.h>
#include <stddefer.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>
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
webcurl_result webdeadline(const media_web_check *check, int64_t deadline) {
 if(check->callback) {
  const webcurl_result result = check->callback(check->context);
  if(result != wc_ok) return result;
 }
 return webcurl_now_ms() >= deadline ? wc_timeout : wc_ok;
}
static void web_res_release(web_resolution *resolution) {
 if(atomic_fetch_sub_explicit(&resolution->references, 1, memory_order_acq_rel) == 1) {
  webcurl_loop_free(resolution->completion);
  free(resolution);
 }
}
static int resolution_main(void *context) {
 web_resolution *resolution = context;
 resolution->result = webcurl_url_resolve(&resolution->url, resolution->addresses, _Countof(resolution->addresses), &resolution->count);
 atomic_store_explicit(&resolution->done, true, memory_order_release);
 webcurl_loop_wake(resolution->completion);
 web_res_release(resolution);
 return 0;
}
static webcurl_result wait_event(webcurl_loop *loop, int64_t deadline, int64_t slice) {
 const int64_t now = webcurl_now_ms();
 webcurl_event event;
 size_t count;
 return webcurl_loop_wait(loop, &event, 1, &count, deadline - now > slice ? now + slice : deadline);
}
static webcurl_result web_resolve(const media_web_check *check, web_resolution *resolution, int64_t deadline) {
 const webcurl_result initial_check = webdeadline(check, deadline);
 if(initial_check != wc_ok) return initial_check;
 webcurl_address address;
 if(out_numeric_addr(&resolution->url, &address)) {
  resolution->addresses[0] = address;
  resolution->count = 1;
  return webdeadline(check, deadline);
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
  const webcurl_result checked = webdeadline(check, deadline);
  if(checked != wc_ok) return checked;
  const webcurl_result waited = wait_event(resolution->completion, deadline, 10);
  if(waited != wc_ok && waited != wc_timeout) return waited;
 }
 const webcurl_result checked = webdeadline(check, deadline);
 return checked == wc_ok ? resolution->result : checked;
}
static webcurl_result wait_stream(const media_web_check *check, webcurl_stream *stream, webcurl_result interest, int64_t deadline) {
 for(;;) {
  webcurl_result result = webdeadline(check, deadline);
  if(result != wc_ok) return result;
  const int64_t now = webcurl_now_ms();
  const int64_t until = deadline - now > 50 ? now + 50 : deadline;
  result = webcurl_stream_wait(stream, interest, until);
  if(result != wc_timeout) return result;
 }
}
static webcurl_result web_connect(const media_web_check *check, web_resolution *resolution, struct ssl_ctx_st *tls, int64_t deadline, webcurl_stream **out) {
 *out = nullptr;
 for(size_t index = 0; index < resolution->count; ++index) {
  webcurl_result result = webdeadline(check, deadline);
  if(result != wc_ok) return result;
  const webcurl_address *address = &resolution->addresses[index];
  webcurl_stream *stream = stream_connect((const struct sockaddr *)&address->address, address->length, tls, tls ? resolution->url.host : nullptr, &result);
  if(!stream) {
   if(result == wc_nomem) return result;
   continue;
  }
  for(;;) {
   result = webdeadline(check, deadline);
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
  const webcurl_result checked = webdeadline(check, deadline);
  if(checked != wc_ok) return checked;
 }
 return wc_io_error;
}
struct web_transfer {
 web_resolution *resolution;
 webcurl_http_client *client;
 webcurl_loop *loop;
 int64_t parked;
 uint32_t interest;
 uint16_t port;
 bool tls;
 char host[url_host_max + 1];
};
void xferfree(web_transfer *transfer) {
 if(!transfer) return;
 webcurl_loop_free(transfer->loop);
 http_client_free(transfer->client);
 xferdone(transfer);
 free(transfer);
}
void xferdone(web_transfer *transfer) {
 if(transfer->resolution) {
  web_res_release(transfer->resolution);
  transfer->resolution = nullptr;
 }
}
static once_flag idle_once = ONCE_FLAG_INIT;
static mtx_t idle_mutex;
static web_transfer *idle[16];
static void idle_init(void) { mtx_init(&idle_mutex, mtx_plain); }
web_transfer *xfertake(const webcurl_url *url) {
 call_once(&idle_once, idle_init);
 mtx_lock(&idle_mutex);
 defer mtx_unlock(&idle_mutex);
 for(size_t i = 0; i < _Countof(idle) && idle[i]; ++i) {
  web_transfer *transfer = idle[i];
  if(transfer->port != url->port || transfer->tls != url->tls || strcmp(transfer->host, url->host) || webcurl_now_ms() - transfer->parked > 170000) continue;
  memmove(idle + i, idle + i + 1, (_Countof(idle) - 1 - i) * sizeof(*idle));
  idle[_Countof(idle) - 1] = nullptr;
  return transfer;
 }
 return nullptr;
}
void xferpark(web_transfer *transfer) {
 if(!web_reusable(transfer)) {
  xferfree(transfer);
  return;
 }
 xferdone(transfer);
 transfer->parked = webcurl_now_ms();
 mtx_lock(&idle_mutex);
 web_transfer *oldest = idle[_Countof(idle) - 1];
 memmove(idle + 1, idle, (_Countof(idle) - 1) * sizeof(*idle));
 *idle = transfer;
 mtx_unlock(&idle_mutex);
 xferfree(oldest);
}
bool web_reusable(const web_transfer *transfer) { return transfer && canreuse(transfer->client); }
webcurl_result xferretry(web_transfer *transfer, const webcurl_request *request, const media_web_check *check, int64_t deadline) {
 const webcurl_result checked = webdeadline(check, deadline);
 if(checked != wc_ok) return checked;
 return http_client_begin(transfer->client, request);
}
webcurl_result xferopen(const webcurl_url *url, const webcurl_request *request, bool allow_icy, const media_web_check *check, int64_t connect_by, web_transfer **out) {
 *out = nullptr;
 webcurl_result result = webdeadline(check, connect_by);
 if(result != wc_ok) return result;
 web_transfer *transfer = calloc(1, sizeof(*transfer));
 if(!transfer) return wc_nomem;
 defer xferfree(transfer);
 transfer->port = url->port;
 transfer->tls = url->tls;
 memcpy(transfer->host, url->host, sizeof(transfer->host));
 web_resolution *resolution = calloc(1, sizeof(*resolution));
 if(!resolution) return wc_nomem;
 atomic_init(&resolution->references, 1);
 atomic_init(&resolution->done, false);
 resolution->url = *url;
 transfer->resolution = resolution;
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
 transfer->client = http_client_create(stream, http_max_head, http_max_head, 16384);
 stream = nullptr;
 if(!transfer->client) return wc_nomem;
 if(allow_icy) client_allow_icy(transfer->client);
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
webcurl_result xferstep(web_transfer *transfer, const media_web_check *check, int64_t deadline, webcurl_bytes *body) {
 for(;;) {
  webcurl_result result = webdeadline(check, deadline);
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
  result = wait_event(transfer->loop, deadline, 50);
  if(result != wc_ok && result != wc_timeout) return result;
 }
}
const webcurl_http_head *xferhead(const web_transfer *transfer) { return http_client_head(transfer->client); }
