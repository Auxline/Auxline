// SPDX-License-Identifier: Apache-2.0
#include "fetch.h"
#include "fetch-body.h"
#include "http/connection.h"
#include "internal/error.h"
#include <stdlib.h>
#include <string.h>
#include "webcurl.h"
bool url_append_encoded(char *output, size_t capacity, size_t *length, strview input) {
 static constexpr char hex[] = "0123456789ABCDEF";
 size_t end = *length;
 if(end >= capacity || (!input.data && input.size)) return false;
 for(size_t i = 0; i < input.size; ++i) {
  const unsigned char c = (unsigned char)input.data[i];
  const bool plain = ascii_alnum(c) || c == '-' || c == '_' || c == '.' || c == '~';
  if(capacity - end <= (plain ? 1 : 3)) return false;
  if(plain) {
   output[end++] = (char)c;
  } else {
   output[end++] = '%';
   output[end++] = hex[c >> 4U];
   output[end++] = hex[c & 15U];
  }
 }
 *length = end;
 output[end] = '\0';
 return true;
}
typedef struct cancel_state {
 cancel_check callback;
 void *context;
 bool cancelled;
} cancel_state;
static bool cancel_latched(void *context) {
 cancel_state *state = context;
 if(!state->cancelled && state->callback) state->cancelled = state->callback(state->context);
 return state->cancelled;
}
static webcurl_bytes bytes(const char *data, size_t size) { return (webcurl_bytes){(const uint8_t *)data, size}; }
static webcurl_bytes literal(const char *data) { return bytes(data, strlen(data)); }
bool http_initialize(void) { return web_tls_context() != nullptr; }
void fetch_close(fetch_session *session) {
 web_transfer_free(session->transfer);
 *session = (fetch_session){};
}
media_result sources_fetch(const fetch_request *request, HttpReply **body, long *http_status, media_error_view *error) {
 *body = nullptr;
 *http_status = 0;
 if(request->redirect_location) request->redirect_location[0] = 0;
 const uint32_t timeout_ms = request->timeout_ms == 0 ? 10000 : request->timeout_ms;
 uint32_t connect_timeout_ms = request->connect_timeout_ms == 0 ? 5000 : request->connect_timeout_ms;
 if(connect_timeout_ms > timeout_ms) connect_timeout_ms = timeout_ms;
 cancel_state cancellation = {.callback = request->is_cancelled, .context = request->cancel_context};
 fetch_request active_request = *request;
 active_request.is_cancelled = cancel_latched;
 active_request.cancel_context = &cancellation;
 request = &active_request;
 if(provider_cancelled(request)) return error_set(error, result_cancelled, error_cancelled, "metadata request cancelled");
 webcurl_url *url = malloc(sizeof(*url));
 if(!url) return error_oom(error);
 if(!webcurl_url_parse(bytes(request->url.data, request->url.size), url)) {
  free(url);
  return error_set(error, result_bad_arg, bad_media_err, "invalid provider url");
 }
 const media_web_check check = {provider_op_check, request};
 webcurl_result result = wc_invalid;
 fetch_session *session = request->session;
 web_transfer *transfer = nullptr;
 HttpReply *response = nullptr;
 long status = 0;
 media_result final_status = op_failed;
 const int64_t now = webcurl_now_ms();
 const int64_t deadline = now + timeout_ms, connect_by = now + connect_timeout_ms;
 char authority[url_host_max + 8U];
 size_t authority_size;
 result = webcurl_url_authority(url, authority, sizeof(authority), &authority_size);
 if(result != wc_ok) goto cleanup;
 webcurl_field fields[37] = {{literal("Host"), bytes(authority, authority_size)},
                             {literal("User-Agent"), request->user_agent.size ? bytes(request->user_agent.data, request->user_agent.size) : literal(useragent)},
                             {literal("Accept-Encoding"), literal("gzip")},
                             {literal("Connection"), literal(session ? "keep-alive" : "close")}};
 size_t field_count = 4;
 bool has_accept = false;
 for(size_t index = 0; index < request->header_count; ++index) {
  const strview header = request->headers[index];
  const char *separator = memchr(header.data, ':', header.size);
  const size_t name_size = (size_t)(separator - header.data);
  const char *value = separator + 1;
  size_t value_size = header.size - name_size - 1U;
  while(value_size && *value == ' ') {
   ++value;
   --value_size;
  }
  const webcurl_bytes name = bytes(header.data, name_size);
  has_accept = has_accept || field_equals(name, "Accept");
  fields[field_count++] = (webcurl_field){name, bytes(value, value_size)};
 }
 if(!has_accept) fields[field_count++] = (webcurl_field){literal("Accept"), literal("*/*")};
 response = reply_create(SIZE_MAX);
 if(!response) {
  result = wc_nomem;
  goto cleanup;
 }
 const webcurl_request wire_request = {.method = literal(request->method == fetch_post ? "POST" : "GET"),
                                       .target = literal(url->target),
                                       .body = bytes(request->body.data, request->body.size),
                                       .fields = fields,
                                       .field_count = field_count};
 if(session) {
  if(session->transfer && (!web_reusable(session->transfer) || strcmp(session->host, url->host))) fetch_close(session);
  transfer = session->transfer;
  session->transfer = nullptr;
 }
 bool reused = transfer != nullptr;
 bool fully_read = false;
 for(;;) {
  result = reused ? web_transfer_restart(transfer, &wire_request, &check, connect_by) : web_transfer_open(url, &wire_request, false, &check, connect_by, &transfer);
  if(result == wc_ok) result = fetch_receive(request, transfer, response, deadline, &status, &fully_read);
  if(result == wc_ok) break;
  if(!reused || status || provider_cancelled(request) || (result != wc_io_error && result != wc_tls_error && result != wc_invalid)) goto cleanup;
  web_transfer_free(transfer);
  transfer = nullptr;
  reused = false;
 }
 *http_status = status;
 *body = response;
 response = nullptr;
 final_status = result_ok;
 const bool redirect = request->method == fetch_get && request->redirect_location && request->redirect_location[0] && status >= 300 && status < 400;
 if(session && fully_read && (status == 200 || redirect) && web_reusable(transfer)) {
  web_transfer_finish(transfer);
  session->transfer = transfer;
  memcpy(session->host, url->host, strlen(url->host) + 1U);
  transfer = nullptr;
 }
cleanup:
 web_transfer_free(transfer);
 reply_free(response);
 free(url);
 if(final_status == result_ok) return final_status;
 if(provider_cancelled(request)) return error_set(error, result_cancelled, error_cancelled, "metadata request cancelled");
 if(result == wc_timeout) return error_set(error, result_timeout, error_timeout, "metadata provider request timed out");
 if(result == wc_limit) return error_set(error, media_rejected, bad_media_err, "provider response exceeds the permitted size");
 if(result == wc_nomem) return error_oom(error);
 return error_set(error, op_failed, error_network, "metadata provider request failed");
}
