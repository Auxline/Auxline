// SPDX-License-Identifier: Apache-2.0
#include "client.h"
#include "links.h"
#include "media/internal/error.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static media_result load_permalink(strview identifier, cancel_check is_cancelled, void *cancel_context, results_builder **out, media_error_view *error) {
 char url[permalink_max + 1U];
 size_t length = 0;
 if(!norm_permalink(identifier, url, sizeof(url), &length)) return error_set(error, media_unsupported, error_no_source, "soundcloud public metadata requires a public permalink");
 static const sources_html_part hydration = {"window.__sc_hydration = ", "</script>"};
 const fetch_request request = {
 .url = {url, length},
 .allowed_host = {"soundcloud.com", sizeof("soundcloud.com") - 1U},
 .response_limit = 1024u * 1024u,
 .is_cancelled = is_cancelled,
 .cancel_context = cancel_context,
 .html_parts = &hydration,
 .html_part_count = 1,
 };
 HttpReply *body = nullptr;
 long http_status = 0;
 media_result status = sources_fetch(&request, &body, &http_status, error);
 if(status != result_ok) return status;
 if(http_status == 200) return sc_parse_html(body, request.url, is_cancelled, cancel_context, out, error);
 reply_free(body);
 return error_set(error, media_rejected, http_status == 404 ? error_no_matches : error_network, "soundcloud public metadata request failed");
}
media_result sc_client_load(strview identifier, cancel_check is_cancelled, void *cancel_context, results_builder **out, media_error_view *error) {
 *out = nullptr;
 media_result status = result_ok;
 char short_url[permalink_max + 1U], location[2048];
 size_t length;
 if(clean_sc_link(identifier, short_url, sizeof(short_url), &length)) {
  const fetch_request request = {.url = {short_url, length},
                                 .allowed_host = {"on.soundcloud.com", 17},
                                 .response_limit = 1024U * 1024U,
                                 .is_cancelled = is_cancelled,
                                 .cancel_context = cancel_context,
                                 .redirect_location = location,
                                 .redirect_capacity = sizeof(location)};
  HttpReply *body = nullptr;
  long code = 0;
  status = sources_fetch(&request, &body, &code, error);
  reply_free(body);
  if(status == result_ok && code >= 300 && code < 400) identifier = text_view(location, strlen(location));
  else if(status == result_ok) status = error_set(error, media_rejected, error_network, "soundcloud redirect failed");
 }
 return status == result_ok ? load_permalink(identifier, is_cancelled, cancel_context, out, error) : status;
}
