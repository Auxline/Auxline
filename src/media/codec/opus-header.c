// SPDX-License-Identifier: Apache-2.0
#include "opus-header.h"
#include "byte-order.h"
#include <stddef.h>
#include <string.h>
bool parse_opus_head(const uint8_t *bytes, size_t size, mediainfo *info, uint16_t *preskip) {
 if(size < 19 || memcmp(bytes, "OpusHead", 8)) return false;
 const uint8_t version = bytes[8];
 const uint8_t channels = bytes[9];
 const uint8_t family = bytes[18];
 if(!version || version > 15 || !channels) return false;
 mediainfo parsed = {.codec = codec_opus, .channels = channels, .mapping_family = family};
 const uint16_t gain_bits = media_read_le16(bytes + 16);
 memcpy(&parsed.opus_gain_q8, &gain_bits, sizeof(parsed.opus_gain_q8));
 if(!family) {
  if(channels > 2 || (version == 1 && size != 19)) return false;
 } else {
  if(family != 1 || channels > 8) return false;
  const size_t required = 21u + (size_t)channels;
  if(size < required || (version == 1 && size != required)) return false;
  const uint8_t streams = bytes[19];
  const uint8_t coupled = bytes[20];
  if(!streams || coupled > streams || streams + coupled > channels) return false;
  parsed.opus_streams = streams;
  parsed.coupled_streams = coupled;
  for(uint8_t channel = 0; channel < channels; ++channel) {
   const uint8_t index = bytes[21u + channel];
   if(index != UINT8_MAX && index >= (uint8_t)(streams + coupled)) return false;
   parsed.opus_mapping[channel] = index;
  }
 }
 *info = parsed;
 *preskip = media_read_le16(bytes + 10);
 return true;
}
