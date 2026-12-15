// SPDX-License-Identifier: Apache-2.0
#include "aac-segments.h"
#include <stdint.h>
static mediastatus adts_read(const uint8_t *input, size_t size, adtshdr *header) {
 if(size < 7) return invalid_media;
 if(!adts_sync(input)) return no_source;
 const adtshdr fields = adts_fields(input);
 if(fields.length < fields.header) return no_source;
 if(size < fields.length) return invalid_media;
 if(size != fields.length || (input[6] & 3U)) return no_source;
 *header = fields;
 return media_ok;
}
mediastatus aac_decoder_decode(aac_demuxer_state *state, const uint8_t *input, size_t input_size, int16_t *pcm, const aac_lc_config **out_format) {
 if(!input_size) return invalid_argument;
 const uint8_t *payload = input;
 size_t payload_size = input_size;
 aac_lc_config format;
 mediastatus status;
 if(state->adts_transport) {
  adtshdr header;
  status = adts_read(input, input_size, &header);
  if(status != media_ok) return status;
  payload = input + header.header;
  payload_size = input_size - header.header;
  if(!payload_size) return invalid_media;
  status = aac_lc_fields(header.profile, header.frequency, header.channels, &format);
  if(status != media_ok) return status;
  if(state->decoder) {
   const aac_lc_config *current = aac_lc_format(state->decoder);
   if(format.sample_rate != current->sample_rate || format.channels != current->channels) return no_source;
  }
 } else if(!state->decoder) {
  status = aac_lc_asc(state->index.config, state->index.config_size, &format);
  if(status != media_ok) return status;
 }
 if(!state->decoder) {
  if(!format.channels || format.channels > aac_ch_max) return no_source;
  state->decoder = aac_lc_create(&format);
  if(!state->decoder) return media_oom;
 }
 status = aac_lc_decode(state->decoder, payload, payload_size, pcm, aac_frame_samples * aac_ch_max);
 if(status != media_ok) return status;
 *out_format = aac_lc_format(state->decoder);
 return media_ok;
}
