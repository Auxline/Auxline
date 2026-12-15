// SPDX-License-Identifier: Apache-2.0
#include "client.h"
#include "../search-internal.h"
#include "../json.h"
#include "internal/error.h"
#include <stdio.h>
media_result apple_client_load(strview identifier, cancel_check is_cancelled, void *cancel_context, results_builder **out, media_error_view *error) {
 *out = nullptr;
 apple_resource resource;
 if(!apple_parse_resource(identifier, &resource)) return error_set(error, media_unsupported, error_no_source, "unsupported apple music resource");
 const search_context context = {is_cancelled, cancel_context};
 char token[token_bytes + 1U];
 long code = 0;
 for(int attempt = 0; attempt < 2; ++attempt) {
  media_result status = search_apple_token(&context, attempt != 0, token, error);
  if(status != result_ok) return status;
  char url[search_url_len], header[token_bytes + 32U];
  const int url_length = snprintf(url, sizeof(url), "https://amp-api.music.apple.com/v1/catalog/%.*s/%s/%.*s", (int)resource.storefront.size, resource.storefront.data,
                                  resource.kind == apple_song    ? "songs"
                                  : resource.kind == apple_album ? "albums"
                                                                 : "playlists",
                                  (int)resource.identifier.size, resource.identifier.data);
  const strview headers[] = {{header, (size_t)snprintf(header, sizeof(header), "Authorization: Bearer %s", token)}, text_from("Origin: https://music.apple.com")};
  HttpReply *body = nullptr;
  status = search_get(&context, (strview){url, (size_t)url_length}, "amp-api.music.apple.com", headers, 2, true, &body, &code, error);
  if(status != result_ok) return status;
  if(code == 200) {
   yyjson_doc *document = json_parse(reply_text(body));
   reply_free(body);
   return apple_parse_catalog(document, &resource, out, error);
  }
  reply_free(body);
  if(code != 401 && code != 403) break;
 }
 return code == 404 ? error_set(error, media_rejected, error_no_matches, "apple music resource not found")
                    : error_set(error, media_rejected, error_network, "apple music catalog request failed");
}
