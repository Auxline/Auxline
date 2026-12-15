// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "client.h"
#include "internal/error.h"
#include "internal/source-url.h"
#include <stdio.h>
#include <string.h>
typedef struct spotify_ref {
 const char *kind;
 strview identifier;
} spotify_ref;
static bool parse_resource(strview input, spotify_ref *resource) {
 if(!input.size || memchr(input.data, '\0', input.size)) return false;
 strview path = input;
 char separator = ':';
 if(!text_take(&path, "spotify:")) {
  static const char host[] = "open.spotify.com";
  if(input.size <= sizeof("https://") - 1u || !ascii_eq(input.data, "https://", sizeof("https://") - 1u) || srcurl_check_ref(input.data, input.size) != source_url_ok) return false;
  if(!url_catalog_path(input.data, input.size, host, sizeof(host) - 1u, &path)) return false;
  if(path.size >= 5 && !memcmp(path.data, "intl-", 5)) {
   const char *slash = memchr(path.data, '/', path.size);
   if(!slash || (size_t)(slash - path.data) != 7) return false;
   if(!ascii_alpha((unsigned char)path.data[5]) || !ascii_alpha((unsigned char)path.data[6])) return false;
   path.size -= 8;
   path.data = slash + 1;
  }
  separator = '/';
 }
 strview type;
 strview identifier;
 if(!url_parts(path.data, path.size, separator, &type, &identifier)) return false;
 if(!spotify_id_valid(identifier)) return false;
 if(text_is(type, "track")) resource->kind = "track";
 else if(text_is(type, "album")) resource->kind = "album";
 else if(text_is(type, "playlist")) resource->kind = "playlist";
 else return false;
 resource->identifier = identifier;
 return true;
}
media_result spotify_client_load(strview identifier, cancel_check is_cancelled, void *cancel_context, results_builder **out, media_error_view *error) {
 *out = nullptr;
 spotify_ref resource;
 if(!parse_resource(identifier, &resource)) return error_set(error, media_unsupported, error_no_source, "unsupported spotify resource");
 char url[96];
 const int length = snprintf(url, sizeof(url), "https://open.spotify.com/embed/%s/%.*s", resource.kind, (int)resource.identifier.size, resource.identifier.data);
 if(length <= 0 || (size_t)length >= sizeof(url)) return result_bad_arg;
 static const sources_html_part metadata = {"<script id=\"__NEXT_DATA__\" type=\"application/json\">", "</script>"};
 const fetch_request request = {.url = {url, (size_t)length},
                                .allowed_host = {"open.spotify.com", 16},
                                .response_limit = 1024U * 1024U,
                                .is_cancelled = is_cancelled,
                                .cancel_context = cancel_context,
                                .html_parts = &metadata,
                                .html_part_count = 1};
 HttpReply *body = nullptr;
 long code = 0;
 media_result status = sources_fetch(&request, &body, &code, error);
 if(status == result_ok) {
  if(code == 200) status = embed_results(reply_text(body), resource.identifier, resource.kind, out, error);
  else status = error_set(error, media_rejected, code == 404 ? error_no_matches : error_network, "spotify public metadata request failed");
 }
 reply_free(body);
 return status;
}
