// SPDX-License-Identifier: Apache-2.0
#include "oauth.h"
#include "fetch.h"
#include "log/log.h"
#include "shared.h"
#include "webcurl.h"
#include <stdio.h>
#include <stdlib.h>
#include <threads.h>
static constexpr char client_id[] = "861556708454-d6dlm3lh05idd8npek18k6be8ba3oc68.apps.googleusercontent.com";
static constexpr char client_secret[] = "SboVhoG9s0rNafixCSGGKXAT";
static constexpr char bearer_prefix[] = "Authorization: Bearer ";
static char refresh_token[1024];
static once_flag access_once = ONCE_FLAG_INIT;
static mtx_t access_mutex;
static int64_t access_until;
static char access_header[yt_auth_cap];
static media_result post(const char *url, const char *form, yyjson_doc **doc, media_error_view *error) {
 const strview headers[] = {text_from("Content-Type: application/x-www-form-urlencoded")};
 const fetch_request request = {.url = text_from(url),
                                .allowed_host = text_from("oauth2.googleapis.com"),
                                .user_agent = text_from("Mozilla/5.0"),
                                .body = text_from(form),
                                .headers = headers,
                                .header_count = _Countof(headers),
                                .response_limit = 65536,
                                .method = fetch_post};
 HttpReply *body = nullptr;
 long code = 0;
 const media_result status = sources_fetch(&request, &body, &code, error);
 if(status != result_ok) return status;
 *doc = yyjson_read((const char *)reply_data(body), reply_size(body), 0);
 reply_free(body);
 return *doc ? result_ok : error_set(error, media_rejected, error_network, "invalid oauth response");
}
media_result yt_login(char **token, media_error_view *error) {
 *token = nullptr;
 if(!http_initialize()) return error_set(error, op_failed, error_network, "tls initialization failed");
 char form[1024];
 snprintf(form, sizeof(form),
          "client_id=%s&scope=http%%3A%%2F%%2Fgdata.youtube.com%%20"
          "https%%3A%%2F%%2Fwww.googleapis.com%%2Fauth%%2Fyoutube",
          client_id);
 yyjson_doc *doc = nullptr;
 media_result status = post("https://oauth2.googleapis.com/device/code", form, &doc, error);
 if(status != result_ok) return status;
 yyjson_val *root = yyjson_doc_get_root(doc);
 const strview device = json_field(root, "device_code");
 const strview code = json_field(root, "user_code");
 const strview url = json_field(root, "verification_url");
 int64_t interval = (int64_t)yyjson_get_uint(yyjson_obj_get(root, "interval"));
 if(interval <= 0) interval = 5;
 const int64_t expires = (int64_t)yyjson_get_uint(yyjson_obj_get(root, "expires_in"));
 const int n = snprintf(form, sizeof(form),
                        "client_id=%s&client_secret=%s&device_code=%.*s"
                        "&grant_type=urn%%3Aietf%%3Aparams%%3Aoauth%%3Agrant-type%%3Adevice_code",
                        client_id, client_secret, (int)device.size, device.data);
 if(!device.size || !code.size || !url.size || n <= 0 || (size_t)n >= sizeof(form)) {
  yyjson_doc_free(doc);
  return error_set(error, media_rejected, access_err, "youtube device login unavailable");
 }
 log_line(log_info, "youtube", "sign in at %.*s · %.*s", (int)url.size, url.data, (int)code.size, code.data);
 yyjson_doc_free(doc);
 for(int64_t waited = 0; waited < expires; waited += interval) {
  thrd_sleep(&(struct timespec){.tv_sec = interval}, nullptr);
  status = post("https://oauth2.googleapis.com/token", form, &doc, error);
  if(status != result_ok) return status;
  root = yyjson_doc_get_root(doc);
  const strview refresh = json_field(root, "refresh_token");
  const strview reason = json_field(root, "error");
  const bool pending = text_is(reason, "authorization_pending");
  const bool slow = text_is(reason, "slow_down");
  if(refresh.size) *token = strndup(refresh.data, refresh.size);
  yyjson_doc_free(doc);
  if(refresh.size) return *token ? result_ok : error_oom(error);
  if(slow) interval += 5;
  if(!pending && !slow) return error_set(error, media_rejected, access_err, "youtube login was denied");
 }
 return error_set(error, result_timeout, error_timeout, "youtube login code expired");
}
bool yt_set_token(strview token) {
 if(token.size >= sizeof(refresh_token)) return false;
 memcpy(refresh_token, token.data, token.size);
 refresh_token[token.size] = 0;
 return true;
}
static void access_init(void) { mtx_init(&access_mutex, mtx_plain); }
static media_result refresh(int64_t now, media_error_view *error) {
 char form[sizeof(refresh_token) + 256];
 snprintf(form, sizeof(form), "client_id=%s&client_secret=%s&refresh_token=%s&grant_type=refresh_token", client_id, client_secret, refresh_token);
 yyjson_doc *doc = nullptr;
 const media_result status = post("https://oauth2.googleapis.com/token", form, &doc, error);
 if(status != result_ok) {
  log_line(log_warn, "youtube", "token refresh failed · %.*s · %s", (int)error->detail.size, error->detail.data, log_ms(webcurl_now_ms() - now).text);
  return status;
 }
 yyjson_val *root = yyjson_doc_get_root(doc);
 const strview access = json_field(root, "access_token");
 const int64_t expires = (int64_t)yyjson_get_uint(yyjson_obj_get(root, "expires_in"));
 const bool valid = access.size && access.size < sizeof(access_header) - sizeof(bearer_prefix) && expires > 60;
 if(valid) {
  memcpy(access_header, bearer_prefix, sizeof(bearer_prefix) - 1);
  memcpy(access_header + sizeof(bearer_prefix) - 1, access.data, access.size);
  access_header[sizeof(bearer_prefix) - 1 + access.size] = 0;
  access_until = now + (expires - 60) * 1000;
 }
 const strview reason = json_field(root, "error");
 if(!valid) log_line(log_warn, "youtube", "token refresh failed · %.*s · %s", (int)reason.size, reason.size ? reason.data : "", log_ms(webcurl_now_ms() - now).text);
 yyjson_doc_free(doc);
 return valid ? result_ok : error_set(error, media_rejected, access_err, "youtube token refresh failed");
}
media_result yt_authorization(char header[yt_auth_cap], media_error_view *error) {
 header[0] = 0;
 if(!refresh_token[0]) return result_ok;
 call_once(&access_once, access_init);
 mtx_lock(&access_mutex);
 const int64_t now = webcurl_now_ms();
 const media_result status = now < access_until ? result_ok : refresh(now, error);
 if(status == result_ok) memcpy(header, access_header, sizeof(access_header));
 mtx_unlock(&access_mutex);
 return status;
}
