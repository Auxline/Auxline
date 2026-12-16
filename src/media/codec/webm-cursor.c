// SPDX-License-Identifier: Apache-2.0
#include "byte-order.h"
#include "webm-state.h"
#include <string.h>
mediastatus webm_cursor_seek(WebmDemuxer *demuxer, uint64_t position) {
 if(position > demuxer->size) return invalid_media;
 const iorc status = position == demuxer->position ? io_view_check(&demuxer->io) : io_view_seek(&demuxer->io, position);
 if(status != io_ok) return packet_status(status);
 demuxer->position = position;
 return media_ok;
}
mediastatus webm_cursor_read(WebmDemuxer *demuxer, uint8_t *buffer, size_t size, uint64_t limit) {
 if(demuxer->position > limit || (uint64_t)size > limit - demuxer->position) return invalid_media;
 if(!size) return media_ok;
 const iorc status = view_read_exact(&demuxer->io, buffer, size);
 if(status != io_ok) {
  uint64_t actual = 0;
  if(io_view_tell(&demuxer->io, &actual) == io_ok) demuxer->position = actual;
  return packet_status(status);
 }
 demuxer->position += (uint64_t)size;
 return media_ok;
}
mediastatus webm_cursor_vint(WebmDemuxer *demuxer, uint64_t limit, ebml_vint *value) {
 uint8_t bytes[8] = {};
 *value = (typeof(*value)){};
 if(demuxer->position >= limit) return invalid_media;
 mediastatus status = webm_cursor_read(demuxer, bytes, 1, limit);
 if(status != media_ok) return status;
 const unsigned width = ebml_vint_width(bytes[0], 0);
 if(!width) return invalid_media;
 status = webm_cursor_read(demuxer, bytes + 1, width - 1u, limit);
 if(status != media_ok) return status;
 return ebml_vint_decode(bytes, width, 0, value) ? media_ok : invalid_media;
}
mediastatus webm_element(WebmDemuxer *demuxer, uint64_t limit, ebml_element *element) {
 uint8_t header[12];
 *element = (typeof(*element)){};
 if(demuxer->position >= limit) return invalid_media;
 const uint64_t start = demuxer->position;
 mediastatus status = webm_cursor_read(demuxer, header, 2, limit);
 if(status != media_ok) return status;
 const unsigned id_width = ebml_vint_width(header[0], 1);
 if(!id_width) return invalid_media;
 status = webm_cursor_read(demuxer, header + 2, id_width - 1u, limit);
 if(status != media_ok) return status;
 const unsigned size_width = ebml_vint_width(header[id_width], 0);
 if(!size_width || size_width > demuxer->max_size_len) return invalid_media;
 status = webm_cursor_read(demuxer, header + id_width + 1u, size_width - 1u, limit);
 if(status != media_ok) return status;
 return ebml_element_decode(header, (size_t)id_width + size_width, start, limit, element) ? media_ok : invalid_media;
}
mediastatus webm_child(WebmDemuxer *demuxer, uint64_t end, size_t *budget, ebml_element *child) {
 if(!*budget) return invalid_media;
 --*budget;
 const mediastatus status = webm_element(demuxer, end, child);
 return status == media_ok && child->unknown ? invalid_media : status;
}
mediastatus webm_int(WebmDemuxer *demuxer, const ebml_element *element, uint64_t *value) {
 uint8_t bytes[8] = {};
 *value = 0;
 if(element->unknown || element->end < demuxer->position || element->end - element->data > sizeof(bytes)) return invalid_media;
 const size_t size = (size_t)(element->end - demuxer->position);
 if(size > sizeof(bytes)) return invalid_media;
 const mediastatus status = webm_cursor_read(demuxer, bytes, size, element->end);
 if(status != media_ok) return status;
 *value = read_be(bytes, size);
 return media_ok;
}
mediastatus webm_int_default(WebmDemuxer *demuxer, const ebml_element *element, uint64_t fallback, uint64_t *value) {
 *value = fallback;
 if(element->end < element->data) return invalid_argument;
 if(element->end == element->data) return media_ok;
 return webm_int(demuxer, element, value);
}
mediastatus webm_signed_int(WebmDemuxer *demuxer, const ebml_element *element, int64_t *value) {
 uint64_t bits = 0;
 const uint64_t width = !element ? 0 : element->end - element->data;
 mediastatus status = webm_int(demuxer, element, &bits);
 *value = 0;
 if(status != media_ok) return status;
 if(width && width < 8 && (bits & (UINT64_C(1) << (width * 8u - 1u)))) bits |= UINT64_MAX << (width * 8u);
 memcpy(value, &bits, sizeof(*value));
 return media_ok;
}
