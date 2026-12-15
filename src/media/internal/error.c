// SPDX-License-Identifier: Apache-2.0
#include "error.h"
#include <string.h>
void error_view_set(media_error_view *view, uint32_t code, const char *detail) {
 if(!view) return;
 *view = (media_error_view){.code = code, .detail = {detail, !detail ? 0 : strlen(detail)}};
}
media_result error_set(media_error_view *view, media_result status, uint32_t code, const char *detail) {
 error_view_set(view, code, detail);
 return status;
}
media_result error_bad_media(media_error_view *view, const char *detail) { return error_set(view, media_rejected, bad_media_err, detail); }
media_result error_access_denied(media_error_view *view, const char *detail) { return error_set(view, media_rejected, access_err, detail); }
media_result error_oom(media_error_view *view) { return error_set(view, result_oom, error_internal, "out of memory"); }
