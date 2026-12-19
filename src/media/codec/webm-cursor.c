// SPDX-License-Identifier: Apache-2.0
#include "byte-order.h"
#include "webm-state.h"
#include <string.h>
mediastatus webm_cursor_seek(WebmDemuxer *demuxer, uint64_t position) {
 if(position > demuxer->size) return invalid_media;
 const iorc status = position == demuxer->position ? media_input_check(demuxer->io) : io_view_seek(demuxer->io, position);
 if(status != io_ok) return packet_status(status);
 demuxer->position = position;
 return media_ok;
}
mediastatus webm_cursor_read(WebmDemuxer *demuxer, uint8_t *buffer, size_t size, uint64_t limit) {
 if(demuxer->position > limit || (uint64_t)size > limit - demuxer->position) return invalid_media;
 if(!size) return media_ok;
 const iorc status = view_read_exact(demuxer->io, buffer, size);
 if(status != io_ok) {
  uint64_t actual = 0;
  if(io_view_tell(demuxer->io, &actual) == io_ok) demuxer->position = actual;
  return packet_status(status);
 }
 demuxer->position += (uint64_t)size;
 return media_ok;
}
mediastatus webm_cursor_vint(WebmDemuxer *demuxer, uint64_t limit, uint64_t *value) {
 uint8_t bytes[8];
 mediastatus status = webm_cursor_read(demuxer, bytes, 1, limit);
 if(status != media_ok) return status;
 const unsigned width = ebml_vint_width(bytes[0]);
 if(!width) return invalid_media;
 status = webm_cursor_read(demuxer, bytes + 1, width - 1u, limit);
 if(status != media_ok) return status;
 *value = ebml_vint_value(bytes, width);
 return media_ok;
}
mediastatus webm_element(WebmDemuxer *demuxer, uint64_t limit, ebml_element *element) {
 uint8_t header[12];
 const uint64_t start = demuxer->position;
 mediastatus status = webm_cursor_read(demuxer, header, 2, limit);
 if(status != media_ok) return status;
 const unsigned id_width = ebml_vint_width(header[0]);
 if(!id_width || id_width > 4) return invalid_media;
 status = webm_cursor_read(demuxer, header + 2, id_width - 1u, limit);
 if(status != media_ok) return status;
 const unsigned size_width = ebml_vint_width(header[id_width]);
 if(!size_width || size_width > demuxer->max_size_len) return invalid_media;
 status = webm_cursor_read(demuxer, header + id_width + 1u, size_width - 1u, limit);
 if(status != media_ok) return status;
 const uint64_t id = read_be(header, id_width);
 const uint64_t marker = UINT64_C(1) << (id_width * 7);
 const uint64_t minimum = id_width == 1 ? marker : marker + (marker >> 7) - 1;
 if(id < minimum || id == marker * 2 - 1) return invalid_media;
 const uint64_t size = ebml_vint_value(header + id_width, size_width);
 const bool unknown = size == (UINT64_C(1) << (size_width * 7)) - 1;
 const uint64_t data = demuxer->position;
 if(!unknown && size > limit - data) return invalid_media;
 *element = (ebml_element){.id = (uint32_t)id, .header = start, .data = data, .end = unknown ? limit : data + size, .unknown = unknown};
 return media_ok;
}
mediastatus webm_child(WebmDemuxer *demuxer, uint64_t end, ebml_element *child) {
 const mediastatus status = webm_element(demuxer, end, child);
 return status == media_ok && child->unknown ? invalid_media : status;
}
mediastatus webm_int(WebmDemuxer *demuxer, const ebml_element *element, uint64_t *value) {
 uint8_t bytes[8];
 if(element->end - element->data > sizeof(bytes)) return invalid_media;
 const size_t size = (size_t)(element->end - element->data);
 const mediastatus status = webm_cursor_read(demuxer, bytes, size, element->end);
 if(status != media_ok) return status;
 *value = read_be(bytes, size);
 return media_ok;
}
mediastatus webm_int_default(WebmDemuxer *demuxer, const ebml_element *element, uint64_t *value) {
 return element->end == element->data ? media_ok : webm_int(demuxer, element, value);
}
mediastatus webm_signed_int(WebmDemuxer *demuxer, const ebml_element *element, int64_t *value) {
 uint64_t bits = 0;
 const uint64_t width = element->end - element->data;
 mediastatus status = webm_int(demuxer, element, &bits);
 *value = 0;
 if(status != media_ok) return status;
 if(width && width < 8 && (bits & (UINT64_C(1) << (width * 8u - 1u)))) bits |= UINT64_MAX << (width * 8u);
 memcpy(value, &bits, sizeof(*value));
 return media_ok;
}
