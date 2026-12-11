// SPDX-License-Identifier: Apache-2.0
#include "opus-decoder.h"
#include "audio.h"
static bool single_cfg_valid(const mediainfo *info) { return info->channels >= 1 && info->channels <= 2 && !info->opus_streams && info->coupled_streams == 0; }
opus_decoder_status opus_decoder_create(const mediainfo *info, opus_reader *decoder, int *opus_error) {
 *opus_error = opus_ok;
 if(decoder->channels) return opus_dec_badarg;
 if(info->mapping_family && info->mapping_family != 1) return opus_bad_mapping;
 const bool multi = info->mapping_family == 1;
 if(multi ? info->channels > 8 || info->opus_streams + info->coupled_streams > info->channels : !single_cfg_valid(info)) return opus_dec_badarg;
 opus_reader next = {.channels = info->channels, .multistream = multi};
 int status;
 if(multi) next.multi = opus_ms_create(pcm_rate, (int)info->channels, (int)info->opus_streams, (int)info->coupled_streams, info->opus_mapping, &status);
 else next.single = opus_decoder_new(pcm_rate, (int)info->channels, &status);
 if(status == opus_bad_arg) return opus_dec_badarg;
 if(status == opus_ok) {
  *decoder = next;
  return opus_decoder_ok;
 }
 *decoder = (opus_reader){};
 *opus_error = status;
 return status == opus_alloc_fail ? opus_decode_nomem : opus_dec_failed;
}
opus_decoder_status opus_decoder_reset(opus_reader *decoder, int16_t gain_q8, int *opus_error) {
 *opus_error = opus_ok;
 if(!decoder->channels) return opus_dec_badarg;
 if(decoder->multistream) opus_ms_rewind(decoder->multi, gain_q8);
 else opus_rewind(decoder->single, gain_q8);
 return opus_decoder_ok;
}
opus_decoder_status opus_dec_float(opus_reader *decoder, const uint8_t *packet, size_t packet_size, float *output, size_t out_sample_cap, int frame_capacity, int *frames,
                                   int *opus_error) {
 *frames = 0;
 *opus_error = opus_ok;
 if(!decoder->channels) return opus_dec_badarg;
 if(packet_size > INT32_MAX) return opus_packet_oversize;
 if(frame_capacity <= 0 || frame_capacity > 5760) return opus_frame_limit;
 if(out_sample_cap < (size_t)frame_capacity * decoder->channels) return opus_out_limit;
 const int decoded = decoder->multistream ? opus_ms_decode(decoder->multi, packet, (opus_int32)packet_size, output, frame_capacity)
                                          : opus_decode_float(decoder->single, packet, (opus_int32)packet_size, output, frame_capacity);
 if(decoded < 0) {
  *opus_error = decoded;
  return opus_decode_failed;
 }
 *frames = decoded;
 return opus_decoder_ok;
}
void opus_decoder_clear(opus_reader *decoder) {
 if(decoder->multistream) opus_ms_free(decoder->multi);
 else opus_decoder_destroy(decoder->single);
 *decoder = (opus_reader){};
}
