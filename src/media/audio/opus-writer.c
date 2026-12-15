// SPDX-License-Identifier: Apache-2.0
#include "opus-writer.h"
#include "pcm.h"
#include <stdlib.h>
opus_writer_status opus_writer_start(OpusEncoder **encoder, int bitrate) {
 if(bitrate < opus_min_bps || bitrate > opus_max_bps) return opus_bad_bitrate;
 OpusEncoder *candidate = opus_encoder_create(bitrate);
 if(!candidate) return writer_create_failed;
 opus_writer_stop(encoder);
 *encoder = candidate;
 return opus_writer_ok;
}
opus_writer_status opus_writer_encode(OpusEncoder *encoder, const float *pcm, unsigned char *output, size_t *written, int *opus_error) {
 *written = 0;
 *opus_error = opus_ok;
 if(!encoder) return writer_inactive;
 if(!finite_pcm(pcm, mixed_samples)) return writer_bad_pcm;
 const int encoded = opus_encode_float(encoder, pcm, framesamples, output, opus_enc_max);
 if(encoded < 0) {
  *opus_error = encoded;
  return writer_encode_failed;
 }
 if(!encoded || (size_t)encoded > opus_enc_max) return opus_bad_packet;
 *written = (size_t)encoded;
 return opus_writer_ok;
}
bool writer_set_bitrate(OpusEncoder *encoder, int bitrate) {
 if(bitrate < opus_min_bps || bitrate > opus_max_bps) return false;
 opus_rate(encoder, bitrate);
 return true;
}
bool writer_reset(OpusEncoder **encoder) {
 if(!*encoder) return false;
 opus_reset(*encoder);
 return true;
}
void opus_writer_stop(OpusEncoder **encoder) {
 free(*encoder);
 *encoder = nullptr;
}
