// SPDX-License-Identifier: Apache-2.0
#include "opus-writer.h"
#include "pcm.h"
bool opus_writer_encode(OpusEncoder *encoder, const float *pcm, unsigned char *output, size_t *written, int *opus_error) {
 *written = 0;
 *opus_error = opus_ok;
 if(!encoder || !finite_pcm(pcm, mixed_samples)) return false;
 const int encoded = opus_encode_float(encoder, pcm, framesamples, output, opus_enc_max);
 if(encoded < 0) {
  *opus_error = encoded;
  return false;
 }
 if(!encoded || (size_t)encoded > opus_enc_max) return false;
 *written = (size_t)encoded;
 return true;
}
