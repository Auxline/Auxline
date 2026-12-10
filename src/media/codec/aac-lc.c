// SPDX-License-Identifier: Apache-2.0
#include "aac-lc.h"
#include "aac-tables.h"
#include <math.h>
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>
static constexpr double aac_pi = 3.14159265358979323846;
static constexpr uint32_t aac_eight_short = 2;
static constexpr uint8_t aac_zero_hcb = 0;
static constexpr uint8_t aac_noise_hcb = 13;
static constexpr uint8_t aac_intensity_hcb2 = 14;
static constexpr size_t aac_max_swb = 64;
static constexpr size_t aac_max_pulses = 4;
static constexpr size_t tns_filters_max = 3;
static constexpr size_t tns_order_max = 20;
const uint32_t aac_sample_rates[13] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
typedef enum elementtype : uint8_t {
 element_sce = 0,
 element_cpe = 1,
 element_lfe = 3,
 element_dse = 4,
 element_pce = 5,
 element_fil = 6,
 element_end = 7,
} elementtype;
typedef struct channellayout {
 uint8_t element_count;
 elementtype elements[5];
 uint8_t output_index[8];
 uint32_t mask;
} channellayout;
static const channellayout layouts[8] = {
{},
{1, {element_sce}, {0}, 0x4},
{1, {element_cpe}, {0, 1}, 0x3},
{2, {element_sce, element_cpe}, {2, 0, 1}, 0x7},
{3, {element_sce, element_cpe, element_sce}, {2, 0, 1, 3}, 0x107},
{3, {element_sce, element_cpe, element_cpe}, {2, 0, 1, 3, 4}, 0x37},
{4, {element_sce, element_cpe, element_cpe, element_lfe}, {2, 0, 1, 4, 5, 3}, 0x3F},
{5, {element_sce, element_cpe, element_cpe, element_cpe, element_lfe}, {2, 0, 1, 6, 7, 4, 5, 3}, 0x63F},
};
typedef struct huffprefix {
 int16_t next;
 uint8_t bits;
} huffprefix;
typedef struct tbl {
 huffprefix huffman[12][256];
 float pow43[((1U << (12U + 1U)) + aac_max_pulses * ((1U << 4U) - 1U))];
 float sine_long[1024];
 float sine_short[128];
 float kbd_long[1024];
 float kbd_short[128];
 float pre_long[512][2];
 float post_long[512][2];
 float pre_short[64][2];
 float post_short[64][2];
 float twiddle_long[256][2];
 float twiddle_short[32][2];
 uint16_t bitrev_long[512];
 uint16_t bitrev_short[64];
} tbl;
static tbl tables;
static once_flag tables_once = ONCE_FLAG_INIT;
typedef struct bit_read {
 const uint8_t *data;
 size_t size_bits;
 size_t position;
 bool overrun;
} bit_read;
typedef struct icsinfo {
 uint32_t window_sequence;
 uint32_t window_shape;
 uint32_t max_sfb;
 uint32_t num_windows;
 uint32_t window_groups;
 uint32_t win_group_len[8];
 uint32_t num_swb;
 const uint16_t *swb;
 uint32_t tns_max_bands;
} icsinfo;
typedef struct tnsdata {
 uint32_t n_filt[8];
 uint32_t length[8][tns_filters_max];
 uint32_t order[8][tns_filters_max];
 uint32_t direction[8][tns_filters_max];
 float coef[8][tns_filters_max][tns_order_max];
} tnsdata;
typedef struct chan {
 icsinfo info;
 uint8_t codebook[8][aac_max_swb];
 int32_t scale[8][aac_max_swb];
 int32_t quant[1024];
 float coef[1024];
 bool tns_present;
 tnsdata tns;
 float overlap[1024];
 uint32_t previous_shape;
} chan;
struct MediaAacLc {
 aac_lc_config config;
 const channellayout *layout;
 uint32_t random_state;
 float frame[2048];
 float fft[512][2];
 chan channels[];
};
static uint32_t read_bits(bit_read *reader, uint32_t count) {
 uint32_t value = 0;
 if(!count) return 0;
 if(reader->position + count > reader->size_bits) {
  reader->overrun = true;
  reader->position = reader->size_bits;
  return 0;
 }
 for(uint32_t index = 0; index < count; ++index) {
  const size_t bit = reader->position + index;
  value = (value << 1U) | (((uint32_t)reader->data[bit >> 3U] >> (7U - (bit & 7U))) & 1U);
 }
 reader->position += count;
 return value;
}
static int32_t read_tree(bit_read *reader, const int16_t *tree, const huffprefix *prefixes) {
 int32_t node = 0;
 unsigned depth = 0;
 if(!reader->overrun && reader->size_bits - reader->position >= 8) {
  const uint8_t *bytes = reader->data + (reader->position >> 3U);
  const unsigned offset = (unsigned)(reader->position & 7U);
  uint8_t prefix = bytes[0];
  if(offset) prefix = (uint8_t)(((unsigned)prefix << offset) | ((unsigned)bytes[1] >> (8U - offset)));
  const huffprefix entry = prefixes[prefix];
  reader->position += entry.bits;
  if(entry.next < 0) return -(int32_t)entry.next - 1;
  node = entry.next;
  depth = entry.bits;
 }
 for(; depth < 32; ++depth) {
  const int16_t next = tree[node * 2 + (int32_t)read_bits(reader, 1)];
  if(reader->overrun) return -1;
  if(next < 0) return -(int32_t)next - 1;
  node = next;
 }
 return -1;
}
static void fft_tables(uint32_t size, float twiddle[][2], uint16_t *bitrev) {
 uint32_t bits = 0;
 while((1U << bits) < size) ++bits;
 for(uint32_t index = 0; index < size; ++index) {
  uint32_t reversed = 0;
  for(uint32_t bit = 0; bit < bits; ++bit) reversed |= ((index >> bit) & 1U) << (bits - 1U - bit);
  bitrev[index] = (uint16_t)reversed;
 }
 for(uint32_t index = 0; index < size / 2U; ++index) {
  const double angle = -2.0 * aac_pi * (double)index / (double)size;
  twiddle[index][0] = (float)cos(angle);
  twiddle[index][1] = (float)sin(angle);
 }
}
static double bessel_i0(double x) {
 double sum = 1.0;
 double term = 1.0;
 for(int k = 1; k < 64; ++k) {
  term *= (x / (2.0 * k)) * (x / (2.0 * k));
  sum += term;
  if(term < sum * 1e-17) break;
 }
 return sum;
}
static void kbd_window(float *window, uint32_t half, double alpha) {
 double kaiser[1025];
 double total = 0.0;
 for(uint32_t index = 0; index <= half; ++index) {
  const double ratio = ((double)index - (double)half / 2.0) / ((double)half / 2.0);
  kaiser[index] = bessel_i0(aac_pi * alpha * sqrt(fmax(0.0, 1.0 - ratio * ratio)));
  total += kaiser[index];
 }
 double running = 0.0;
 for(uint32_t index = 0; index < half; ++index) {
  running += kaiser[index];
  window[index] = (float)sqrt(running / total);
 }
}
static void build_huff_prefixes(huffprefix *prefixes, const int16_t *tree) {
 for(unsigned prefix = 0; prefix < 256; ++prefix) {
  int16_t node = 0;
  uint8_t bits = 0;
  do {
   node = tree[node * 2 + (int32_t)((prefix >> (7U - bits)) & 1U)];
   ++bits;
  } while(node >= 0 && bits < 8);
  prefixes[prefix] = (huffprefix){node, bits};
 }
}
static void build_tables(void) {
 build_huff_prefixes(tables.huffman[0], aac_sf_tree);
 for(size_t index = 0; index < 11; ++index) build_huff_prefixes(tables.huffman[index + 1U], aac_spectral_trees[index]);
 for(size_t index = 0; index < ((1U << (12U + 1U)) + aac_max_pulses * ((1U << 4U) - 1U)); ++index) tables.pow43[index] = (float)pow((double)index, 4.0 / 3.0);
 for(uint32_t index = 0; index < 1024; ++index) tables.sine_long[index] = (float)sin(aac_pi / 2048.0 * ((double)index + 0.5));
 for(uint32_t index = 0; index < 128; ++index) tables.sine_short[index] = (float)sin(aac_pi / 256.0 * ((double)index + 0.5));
 kbd_window(tables.kbd_long, 1024, 4.0);
 kbd_window(tables.kbd_short, 128, 6.0);
 for(uint32_t index = 0; index < 512; ++index) {
  const double pre = -aac_pi * ((double)index + 0.25) / 1024.0;
  const double post = -aac_pi * (double)index / 1024.0;
  tables.pre_long[index][0] = (float)cos(pre);
  tables.pre_long[index][1] = (float)sin(pre);
  tables.post_long[index][0] = (float)cos(post);
  tables.post_long[index][1] = (float)sin(post);
 }
 for(uint32_t index = 0; index < 64; ++index) {
  const double pre = -aac_pi * ((double)index + 0.25) / 128.0;
  const double post = -aac_pi * (double)index / 128.0;
  tables.pre_short[index][0] = (float)cos(pre);
  tables.pre_short[index][1] = (float)sin(pre);
  tables.post_short[index][0] = (float)cos(post);
  tables.post_short[index][1] = (float)sin(post);
 }
 fft_tables(512, tables.twiddle_long, tables.bitrev_long);
 fft_tables(64, tables.twiddle_short, tables.bitrev_short);
}
static void fft_pass(float data[][2], uint32_t size, uint32_t half, const float twiddle[][2]) {
 const uint32_t span = half * 2U;
 const uint32_t step = size / span;
 for(uint32_t start = 0; start < size; start += span) {
  for(uint32_t index = 0; index < half; ++index) {
   const float wr = twiddle[index * step][0];
   const float wi = twiddle[index * step][1];
   float *top = data[start + index];
   float *bottom = data[start + index + half];
   const float tr = bottom[0] * wr - bottom[1] * wi;
   const float ti = bottom[0] * wi + bottom[1] * wr;
   bottom[0] = top[0] - tr;
   bottom[1] = top[1] - ti;
   top[0] += tr;
   top[1] += ti;
  }
 }
}
static void fft(float data[][2], uint32_t size, const float twiddle[][2], const uint16_t *bitrev) {
 for(uint32_t index = 0; index < size; ++index) {
  const uint32_t other = bitrev[index];
  if(other > index) {
   const float re = data[index][0];
   const float im = data[index][1];
   data[index][0] = data[other][0];
   data[index][1] = data[other][1];
   data[other][0] = re;
   data[other][1] = im;
  }
 }
 fft_pass(data, size, 1, twiddle);
 fft_pass(data, size, 2, twiddle);
 fft_pass(data, size, 4, twiddle);
 for(uint32_t half = 8; half < size; half <<= 1) fft_pass(data, size, half, twiddle);
}
static void imdct(MediaAacLc *decoder, const float *input, float *output, uint32_t half_length) {
 const bool is_long = half_length == 1024;
 const uint32_t quarter = half_length / 2U;
 const float (*pre)[2] = is_long ? tables.pre_long : tables.pre_short;
 const float (*post)[2] = is_long ? tables.post_long : tables.post_short;
 float (*work)[2] = decoder->fft;
 for(uint32_t index = 0; index < quarter; ++index) {
  const float re = input[2U * index];
  const float im = input[half_length - 1U - 2U * index];
  work[index][0] = re * pre[index][0] - im * pre[index][1];
  work[index][1] = re * pre[index][1] + im * pre[index][0];
 }
 fft(work, quarter, is_long ? tables.twiddle_long : tables.twiddle_short, is_long ? tables.bitrev_long : tables.bitrev_short);
 const float scale = 1.0f / (float)half_length;
 float dct[1024];
 for(uint32_t index = 0; index < quarter; ++index) {
  const float re = work[index][0] * post[index][0] - work[index][1] * post[index][1];
  const float im = work[index][0] * post[index][1] + work[index][1] * post[index][0];
  dct[2U * index] = re * scale;
  dct[half_length - 1U - 2U * index] = -im * scale;
 }
 memcpy(output, dct + quarter, quarter * sizeof(*output));
 for(uint32_t index = 0; index < half_length; ++index) output[quarter + index] = -dct[half_length - 1U - index];
 for(uint32_t index = 0; index < quarter; ++index) output[3U * quarter + index] = -dct[index];
}
static const float *rising(uint32_t shape, bool is_long) {
 if(is_long) return shape != 0 ? tables.kbd_long : tables.sine_long;
 return shape != 0 ? tables.kbd_short : tables.sine_short;
}
static void filterbank(MediaAacLc *decoder, chan *channel) {
 const icsinfo *info = &channel->info;
 float *frame = decoder->frame;
 const float *long_previous = rising(channel->previous_shape, true);
 const float *long_current = rising(info->window_shape, true);
 const float *short_previous = rising(channel->previous_shape, false);
 const float *short_current = rising(info->window_shape, false);
 if(info->window_sequence == aac_eight_short) {
  float buffer[256];
  memset(frame, 0, sizeof(decoder->frame));
  for(uint32_t window = 0; window < 8; ++window) {
   imdct(decoder, channel->coef + window * 128U, buffer, 128);
   const float *left = window == 0 ? short_previous : short_current;
   float *target = frame + 448U + window * 128U;
   for(uint32_t index = 0; index < 128; ++index) {
    target[index] += buffer[index] * left[index];
    target[128U + index] += buffer[128U + index] * short_current[127U - index];
   }
  }
 } else {
  imdct(decoder, channel->coef, frame, 1024);
  if(info->window_sequence == 3) {
   for(uint32_t index = 0; index < 448; ++index) frame[index] = 0.0f;
   for(uint32_t index = 0; index < 128; ++index) frame[448U + index] *= short_previous[index];
  } else {
   for(uint32_t index = 0; index < 1024; ++index) frame[index] *= long_previous[index];
  }
  if(info->window_sequence == 1) {
   for(uint32_t index = 0; index < 128; ++index) frame[1472U + index] *= short_current[127U - index];
   for(uint32_t index = 1600; index < 2048; ++index) frame[index] = 0.0f;
  } else {
   for(uint32_t index = 0; index < 1024; ++index) frame[1024U + index] *= long_current[1023U - index];
  }
 }
 for(uint32_t index = 0; index < 1024; ++index) {
  frame[index] += channel->overlap[index];
  channel->overlap[index] = frame[1024U + index];
 }
 channel->previous_shape = info->window_shape;
}
static mediastatus read_ics_info(bit_read *reader, const aac_lc_config *config, icsinfo *info) {
 read_bits(reader, 1);
 info->window_sequence = read_bits(reader, 2);
 info->window_shape = read_bits(reader, 1);
 const uint32_t index = config->rate_index;
 if(info->window_sequence == aac_eight_short) {
  info->max_sfb = read_bits(reader, 4);
  const uint32_t grouping = read_bits(reader, 7);
  info->num_windows = 8;
  info->window_groups = 1;
  info->win_group_len[0] = 1;
  for(uint32_t bit = 0; bit < 7; ++bit) {
   if((grouping >> (6U - bit)) & 1U) {
    info->win_group_len[info->window_groups - 1U]++;
   } else {
    info->win_group_len[info->window_groups] = 1;
    info->window_groups++;
   }
  }
  info->num_swb = swb_count_short[index];
  info->swb = swb_offset_short[index];
  info->tns_max_bands = tns_bands_short[index];
 } else {
  info->max_sfb = read_bits(reader, 6);
  info->num_windows = 1;
  info->window_groups = 1;
  info->win_group_len[0] = 1;
  info->num_swb = swb_count_long[index];
  info->swb = swb_offset_long[index];
  info->tns_max_bands = tns_bands_long[index];
  if(read_bits(reader, 1)) return no_source;
 }
 if(reader->overrun || info->max_sfb > info->num_swb) return decode_failure;
 return media_ok;
}
static mediastatus read_section_data(bit_read *reader, chan *channel) {
 const icsinfo *info = &channel->info;
 const bool is_short = info->window_sequence == aac_eight_short;
 const uint32_t length_bits = is_short ? 3 : 5;
 const uint32_t escape = (1U << length_bits) - 1U;
 for(uint32_t group = 0; group < info->window_groups; ++group) {
  uint32_t band = 0;
  while(band < info->max_sfb) {
   const uint32_t codebook = read_bits(reader, 4);
   uint32_t length = 0;
   uint32_t increment;
   if(codebook == 12) return decode_failure;
   do {
    increment = read_bits(reader, length_bits);
    length += increment;
    if(reader->overrun || length > info->max_sfb) return decode_failure;
   } while(increment == escape);
   if(band + length > info->max_sfb) return decode_failure;
   for(uint32_t index = 0; index < length; ++index) channel->codebook[group][band + index] = (uint8_t)codebook;
   band += length;
  }
  for(; band < aac_max_swb; ++band) channel->codebook[group][band] = aac_zero_hcb;
 }
 return media_ok;
}
static mediastatus read_scale_factors(bit_read *reader, chan *channel, uint32_t global_gain) {
 const icsinfo *info = &channel->info;
 int32_t scale = (int32_t)global_gain;
 int32_t noise = (int32_t)global_gain - 90;
 int32_t intensity = 0;
 bool noise_first = true;
 for(uint32_t group = 0; group < info->window_groups; ++group) {
  for(uint32_t band = 0; band < info->max_sfb; ++band) {
   const uint8_t codebook = channel->codebook[group][band];
   if(codebook == aac_zero_hcb) {
    channel->scale[group][band] = 0;
   } else if(codebook == 15 || codebook == aac_intensity_hcb2) {
    const int32_t delta = read_tree(reader, aac_sf_tree, tables.huffman[0]);
    if(delta < 0) return decode_failure;
    intensity += delta - 60;
    channel->scale[group][band] = intensity;
   } else if(codebook == aac_noise_hcb) {
    if(noise_first) {
     noise += (int32_t)read_bits(reader, 9) - 256;
     noise_first = false;
    } else {
     const int32_t delta = read_tree(reader, aac_sf_tree, tables.huffman[0]);
     if(delta < 0) return decode_failure;
     noise += delta - 60;
    }
    channel->scale[group][band] = noise;
   } else {
    const int32_t delta = read_tree(reader, aac_sf_tree, tables.huffman[0]);
    if(delta < 0) return decode_failure;
    scale += delta - 60;
    if(scale < 0 || scale > 255) return decode_failure;
    channel->scale[group][band] = scale;
   }
   if(reader->overrun) return decode_failure;
  }
 }
 return media_ok;
}
static mediastatus read_tns(bit_read *reader, chan *channel) {
 const icsinfo *info = &channel->info;
 const bool is_short = info->window_sequence == aac_eight_short;
 const uint32_t max_order = is_short ? 7 : 12;
 tnsdata *tns = &channel->tns;
 for(uint32_t window = 0; window < info->num_windows; ++window) {
  tns->n_filt[window] = read_bits(reader, is_short ? 1 : 2);
  if(!tns->n_filt[window]) continue;
  const uint32_t resolution = read_bits(reader, 1) + 3U;
  for(uint32_t filter = 0; filter < tns->n_filt[window]; ++filter) {
   tns->length[window][filter] = read_bits(reader, is_short ? 4 : 6);
   const uint32_t order = read_bits(reader, is_short ? 3 : 5);
   if(order > max_order) return decode_failure;
   tns->order[window][filter] = order;
   if(!order) continue;
   tns->direction[window][filter] = read_bits(reader, 1);
   const uint32_t compress = read_bits(reader, 1);
   const uint32_t bits = resolution - compress;
   const double positive = ((double)(1U << (resolution - 1U)) - 0.5) / (aac_pi / 2.0);
   const double negative = ((double)(1U << (resolution - 1U)) + 0.5) / (aac_pi / 2.0);
   double parcor[tns_order_max];
   for(uint32_t index = 0; index < order; ++index) {
    const uint32_t raw = read_bits(reader, bits);
    const int32_t value = (raw & (1U << (bits - 1U))) != 0 ? (int32_t)raw - (int32_t)(1U << bits) : (int32_t)raw;
    parcor[index] = sin((double)value / (value >= 0 ? positive : negative));
   }
   double lpc[tns_order_max];
   double previous[tns_order_max];
   for(uint32_t step = 0; step < order; ++step) {
    memcpy(previous, lpc, step * sizeof(*lpc));
    for(uint32_t index = 0; index < step; ++index) lpc[index] = previous[index] + parcor[step] * previous[step - 1U - index];
    lpc[step] = parcor[step];
   }
   for(uint32_t index = 0; index < order; ++index) tns->coef[window][filter][index] = (float)lpc[index];
  }
 }
 return reader->overrun ? decode_failure : media_ok;
}
static mediastatus read_spectral(bit_read *reader, chan *channel) {
 const icsinfo *info = &channel->info;
 int32_t interleaved[1024];
 memset(interleaved, 0, sizeof(interleaved));
 uint32_t window_start = 0;
 for(uint32_t group = 0; group < info->window_groups; ++group) {
  const uint32_t group_length = info->win_group_len[group];
  int32_t *base = interleaved + window_start * (info->num_windows == 8 ? 128 : 0);
  for(uint32_t band = 0; band < info->max_sfb; ++band) {
   const uint8_t codebook = channel->codebook[group][band];
   const uint32_t start = group_length * info->swb[band];
   const uint32_t end = group_length * info->swb[band + 1U];
   if(codebook == aac_zero_hcb || codebook >= aac_noise_hcb) continue;
   const int16_t *tree = aac_spectral_trees[codebook - 1U];
   const bool quad = codebook <= 4;
   const bool is_unsigned = codebook == 3 || codebook == 4 || codebook >= 7;
   for(uint32_t position = start; position < end; position += quad ? 4 : 2) {
    const int32_t symbol = read_tree(reader, tree, tables.huffman[codebook]);
    int32_t values[4];
    uint32_t count;
    if(symbol < 0) return decode_failure;
    if(quad) {
     const int32_t offset = is_unsigned ? 0 : 1;
     values[0] = symbol / 27 - offset;
     values[1] = symbol / 9 % 3 - offset;
     values[2] = symbol / 3 % 3 - offset;
     values[3] = symbol % 3 - offset;
     count = 4;
    } else {
     const int32_t modulus = codebook <= 6 ? 9 : (codebook <= 8 ? 8 : (codebook <= 10 ? 13 : 17));
     const int32_t offset = is_unsigned ? 0 : 4;
     values[0] = symbol / modulus - offset;
     values[1] = symbol % modulus - offset;
     count = 2;
    }
    if(is_unsigned) {
     for(uint32_t index = 0; index < count; ++index) {
      if(values[index] && read_bits(reader, 1)) values[index] = -values[index];
     }
    }
    if(codebook == 11) {
     for(uint32_t index = 0; index < count; ++index) {
      const int32_t magnitude = abs(values[index]);
      if(magnitude != 16) continue;
      uint32_t width = 4;
      while(read_bits(reader, 1)) {
       if(++width > 12 || reader->overrun) return decode_failure;
      }
      const int32_t escaped = (int32_t)((1U << width) + read_bits(reader, width));
      values[index] = values[index] < 0 ? -escaped : escaped;
     }
    }
    if(reader->overrun) return decode_failure;
    for(uint32_t index = 0; index < count; ++index) base[position + index] = values[index];
   }
  }
  window_start += group_length;
 }
 if(info->num_windows == 1) {
  memcpy(channel->quant, interleaved, sizeof(channel->quant));
  return media_ok;
 }
 memset(channel->quant, 0, sizeof(channel->quant));
 window_start = 0;
 for(uint32_t group = 0; group < info->window_groups; ++group) {
  const uint32_t group_length = info->win_group_len[group];
  const int32_t *base = interleaved + window_start * 128U;
  for(uint32_t band = 0; band < info->max_sfb; ++band) {
   const uint32_t width = info->swb[band + 1U] - info->swb[band];
   for(uint32_t window = 0; window < group_length; ++window) {
    const int32_t *source = base + group_length * info->swb[band] + window * width;
    int32_t *target = channel->quant + (window_start + window) * 128U + info->swb[band];
    memcpy(target, source, width * sizeof(*target));
   }
  }
  window_start += group_length;
 }
 return media_ok;
}
static mediastatus read_ics(MediaAacLc *decoder, bit_read *reader, chan *channel, bool common_window) {
 const uint32_t global_gain = read_bits(reader, 8);
 mediastatus result;
 if(!common_window) {
  result = read_ics_info(reader, &decoder->config, &channel->info);
  if(result != media_ok) return result;
 }
 result = read_section_data(reader, channel);
 if(result != media_ok) return result;
 result = read_scale_factors(reader, channel, global_gain);
 if(result != media_ok) return result;
 uint32_t pulse_count = 0;
 uint32_t pulse_offset[aac_max_pulses];
 uint32_t pulse_amp[aac_max_pulses];
 if(read_bits(reader, 1)) {
  if(channel->info.window_sequence == aac_eight_short) return decode_failure;
  pulse_count = read_bits(reader, 2) + 1U;
  const uint32_t start_band = read_bits(reader, 6);
  if(start_band >= channel->info.num_swb) return decode_failure;
  uint32_t offset = channel->info.swb[start_band];
  for(uint32_t index = 0; index < pulse_count; ++index) {
   offset += read_bits(reader, 5);
   if(offset >= 1024) return decode_failure;
   pulse_offset[index] = offset;
   pulse_amp[index] = read_bits(reader, 4);
  }
 }
 channel->tns_present = read_bits(reader, 1) != 0;
 if(channel->tns_present) {
  result = read_tns(reader, channel);
  if(result != media_ok) return result;
 }
 if(read_bits(reader, 1)) return no_source;
 if(reader->overrun) return decode_failure;
 result = read_spectral(reader, channel);
 if(result != media_ok) return result;
 for(uint32_t index = 0; index < pulse_count; ++index) {
  int32_t *value = &channel->quant[pulse_offset[index]];
  *value = *value > 0 ? *value + (int32_t)pulse_amp[index] : *value - (int32_t)pulse_amp[index];
 }
 return media_ok;
}
static float random_value(MediaAacLc *decoder) {
 decoder->random_state = decoder->random_state * 1'664'525U + 1'013'904'223U;
 return (float)(int32_t)decoder->random_state;
}
static void dequantize(MediaAacLc *decoder, chan *channel) {
 const icsinfo *info = &channel->info;
 memset(channel->coef, 0, sizeof(channel->coef));
 uint32_t window_start = 0;
 for(uint32_t group = 0; group < info->window_groups; ++group) {
  for(uint32_t band = 0; band < info->max_sfb; ++band) {
   const uint8_t codebook = channel->codebook[group][band];
   if(codebook == aac_zero_hcb || codebook == 15 || codebook == aac_intensity_hcb2) continue;
   const uint32_t first = info->swb[band];
   const uint32_t last = info->swb[band + 1U];
   for(uint32_t window = 0; window < info->win_group_len[group]; ++window) {
    const uint32_t offset = (window_start + window) * (info->num_windows == 8 ? 128 : 0);
    if(codebook == aac_noise_hcb) {
     float energy = 0.0f;
     for(uint32_t index = first; index < last; ++index) {
      const float value = random_value(decoder);
      channel->coef[offset + index] = value;
      energy += value * value;
     }
     const float gain = exp2f(0.25f * (float)channel->scale[group][band]) / sqrtf(energy);
     for(uint32_t index = first; index < last; ++index) channel->coef[offset + index] *= gain;
     continue;
    }
    const float gain = exp2f(0.25f * (float)(channel->scale[group][band] - 100));
    for(uint32_t index = first; index < last; ++index) {
     const int32_t quant = channel->quant[offset + index];
     const uint32_t magnitude = (uint32_t)abs(quant);
     const float value = tables.pow43[magnitude];
     channel->coef[offset + index] = (quant < 0 ? -value : value) * gain;
    }
   }
  }
  window_start += info->win_group_len[group];
 }
}
static void apply_stereo(chan *left, chan *right, uint32_t ms_mask_present, const uint8_t ms_used[8][aac_max_swb]) {
 const icsinfo *info = &right->info;
 uint32_t window_start = 0;
 for(uint32_t group = 0; group < info->window_groups; ++group) {
  for(uint32_t band = 0; band < info->max_sfb; ++band) {
   const uint8_t left_codebook = left->codebook[group][band];
   const uint8_t right_codebook = right->codebook[group][band];
   const bool used = ms_mask_present == 2 || (ms_mask_present == 1 && ms_used[group][band]);
   const uint32_t first = info->swb[band];
   const uint32_t last = info->swb[band + 1U];
   for(uint32_t window = 0; window < info->win_group_len[group]; ++window) {
    const uint32_t offset = (window_start + window) * (info->num_windows == 8 ? 128 : 0);
    float *l = left->coef + offset;
    float *r = right->coef + offset;
    if(right_codebook == 15 || right_codebook == aac_intensity_hcb2) {
     float scale = exp2f(-0.25f * (float)right->scale[group][band]);
     if(right_codebook == aac_intensity_hcb2) scale = -scale;
     if(ms_mask_present == 1 && ms_used[group][band]) scale = -scale;
     for(uint32_t index = first; index < last; ++index) r[index] = l[index] * scale;
    } else if(used && left_codebook == aac_noise_hcb && right_codebook == aac_noise_hcb) {
     const float ratio = exp2f(0.25f * (float)(right->scale[group][band] - left->scale[group][band]));
     for(uint32_t index = first; index < last; ++index) r[index] = l[index] * ratio;
    } else if(used && left_codebook < aac_noise_hcb && right_codebook < aac_noise_hcb) {
     for(uint32_t index = first; index < last; ++index) {
      const float mid = l[index];
      const float side = r[index];
      l[index] = mid + side;
      r[index] = mid - side;
     }
    }
   }
  }
  window_start += info->win_group_len[group];
 }
}
static void apply_tns(chan *channel) {
 const icsinfo *info = &channel->info;
 const tnsdata *tns = &channel->tns;
 const uint32_t limit = info->tns_max_bands < info->max_sfb ? info->tns_max_bands : info->max_sfb;
 for(uint32_t window = 0; window < info->num_windows; ++window) {
  float *coef = channel->coef + window * (info->num_windows == 8 ? 128 : 0);
  uint32_t bottom = info->num_swb;
  for(uint32_t filter = 0; filter < tns->n_filt[window]; ++filter) {
   const uint32_t top = bottom;
   const uint32_t length = tns->length[window][filter];
   bottom = top > length ? top - length : 0;
   const uint32_t order = tns->order[window][filter];
   if(!order) continue;
   const uint32_t start_band = bottom < limit ? bottom : limit;
   const uint32_t end_band = top < limit ? top : limit;
   const int32_t start = (int32_t)info->swb[start_band];
   const int32_t end = (int32_t)info->swb[end_band];
   const int32_t size = end - start;
   if(size <= 0) continue;
   const int32_t step = tns->direction[window][filter] != 0 ? -1 : 1;
   int32_t position = step < 0 ? end - 1 : start;
   const float *lpc = tns->coef[window][filter];
   for(int32_t index = 0; index < size; ++index, position += step) {
    const int32_t history = index < (int32_t)order ? index : (int32_t)order;
    for(int32_t tap = 1; tap <= history; ++tap) coef[position] -= lpc[tap - 1] * coef[position - tap * step];
   }
  }
 }
}
static mediastatus skip_bits(bit_read *reader, size_t bits) {
 if(reader->position + bits > reader->size_bits) return decode_failure;
 reader->position += bits;
 return media_ok;
}
static mediastatus skip_pce(bit_read *reader) {
 read_bits(reader, 4);
 read_bits(reader, 2);
 read_bits(reader, 4);
 const uint32_t front = read_bits(reader, 4);
 const uint32_t side = read_bits(reader, 4);
 const uint32_t back = read_bits(reader, 4);
 const uint32_t lfe = read_bits(reader, 2);
 const uint32_t data = read_bits(reader, 3);
 const uint32_t cc = read_bits(reader, 4);
 for(uint32_t index = 0; index < 3; ++index) {
  if(read_bits(reader, 1)) (void)read_bits(reader, index == 2 ? 3 : 4);
 }
 if(skip_bits(reader, (size_t)(front + side + back) * 5U + (size_t)lfe * 4U + (size_t)data * 4U + (size_t)cc * 5U) != media_ok) return decode_failure;
 reader->position = (reader->position + 7U) & ~(size_t)7;
 const uint32_t comment = read_bits(reader, 8);
 return reader->overrun ? decode_failure : skip_bits(reader, (size_t)comment * 8U);
}
static mediastatus skip_fill(bit_read *reader) {
 uint32_t count = read_bits(reader, 4);
 if(count == 15) count += read_bits(reader, 8) - 1U;
 if(reader->overrun) return decode_failure;
 if(!count) return media_ok;
 const uint32_t extension = read_bits(reader, 4);
 if(extension == 0xD || extension == 0xE) return no_source;
 return skip_bits(reader, (size_t)count * 8U - 4U);
}
static mediastatus decode_channel_pair(MediaAacLc *decoder, bit_read *reader, chan *left, chan *right) {
 const bool common_window = read_bits(reader, 1) != 0;
 uint32_t ms_mask_present = 0;
 uint8_t ms_used[8][aac_max_swb] = {};
 mediastatus result;
 if(common_window) {
  result = read_ics_info(reader, &decoder->config, &left->info);
  if(result != media_ok) return result;
  right->info = left->info;
  ms_mask_present = read_bits(reader, 2);
  if(ms_mask_present == 3) return decode_failure;
  if(ms_mask_present == 1) {
   for(uint32_t group = 0; group < left->info.window_groups; ++group) {
    for(uint32_t band = 0; band < left->info.max_sfb; ++band) ms_used[group][band] = (uint8_t)read_bits(reader, 1);
   }
  }
 }
 result = read_ics(decoder, reader, left, common_window);
 if(result != media_ok) return result;
 result = read_ics(decoder, reader, right, common_window);
 if(result != media_ok) return result;
 dequantize(decoder, left);
 dequantize(decoder, right);
 if(common_window) apply_stereo(left, right, ms_mask_present, ms_used);
 return media_ok;
}
mediastatus aac_lc_fields(uint32_t aac_object, uint32_t rate_index, uint32_t channel_config, aac_lc_config *parsed) {
 *parsed = (aac_lc_config){};
 if(aac_object != 2 || rate_index >= _Countof(aac_sample_rates) || !channel_config || channel_config > 7) return no_source;
 uint32_t channels = 0;
 for(uint32_t index = 0; index < layouts[channel_config].element_count; ++index) channels += layouts[channel_config].elements[index] == element_cpe ? 2 : 1;
 *parsed = (aac_lc_config){
 .rate_index = rate_index,
 .sample_rate = aac_sample_rates[rate_index],
 .channel_config = channel_config,
 .channels = channels,
 .channel_mask = layouts[channel_config].mask,
 };
 return media_ok;
}
mediastatus aac_lc_asc(const uint8_t *config, size_t config_size, aac_lc_config *parsed) {
 if(config_size < 2) return decode_failure;
 bit_read reader = {config, config_size * 8U, 0, false};
 uint32_t aac_object = read_bits(&reader, 5);
 if(aac_object == 31) aac_object = 32U + read_bits(&reader, 6);
 const uint32_t rate_index = read_bits(&reader, 4);
 if(rate_index == 15) return no_source;
 const uint32_t channel_config = read_bits(&reader, 4);
 if(aac_object != 2) return no_source;
 if(read_bits(&reader, 1) || read_bits(&reader, 1) || read_bits(&reader, 1)) return no_source;
 if(reader.overrun) return decode_failure;
 if(reader.size_bits - reader.position >= 16) {
  const size_t mark = reader.position;
  if(read_bits(&reader, 11) == 0x2B7 && read_bits(&reader, 5) == 5 && (reader.position == reader.size_bits || read_bits(&reader, 1))) return no_source;
  reader.position = mark;
 }
 return aac_lc_fields(aac_object, rate_index, channel_config, parsed);
}
const aac_lc_config *aac_lc_format(const MediaAacLc *decoder) { return &decoder->config; }
MediaAacLc *aac_lc_create(const aac_lc_config *config) {
 if(!config->channels || config->channels > 8 || !config->channel_config || config->channel_config > 7) return nullptr;
 size_t channel_bytes;
 size_t alloc_size;
 if(ckd_mul(&channel_bytes, (size_t)config->channels, sizeof(chan)) || ckd_add(&alloc_size, sizeof(MediaAacLc), channel_bytes)) return nullptr;
 call_once(&tables_once, build_tables);
 MediaAacLc *decoder = calloc(1, alloc_size);
 if(!decoder) return nullptr;
 decoder->config = *config;
 decoder->layout = &layouts[config->channel_config];
 decoder->random_state = 0x1F2E3D4C;
 return decoder;
}
static void store_pcm(const float *frame, int16_t *pcm, uint32_t stride) {
 for(uint32_t sample = 0; sample < aac_frame_samples; ++sample) {
  const float value = nearbyintf(frame[sample]);
  pcm[(size_t)sample * stride] = (int16_t)(value > 32767.0f ? 32767.0f : (value < -32768.0f ? -32768.0f : value));
 }
}
mediastatus aac_lc_decode(MediaAacLc *decoder, const uint8_t *payload, size_t payload_size, int16_t *pcm, size_t pcm_capacity) {
 size_t pcm_needed;
 if(ckd_mul(&pcm_needed, (size_t)decoder->config.channels, (size_t)aac_frame_samples) || pcm_capacity < pcm_needed || payload_size > SIZE_MAX / 8U) return decode_failure;
 bit_read reader = {payload, payload_size * 8U, 0, false};
 const channellayout *layout = decoder->layout;
 uint32_t element = 0;
 uint32_t slot = 0;
 for(;;) {
  const uint32_t id = read_bits(&reader, 3);
  if(reader.overrun) return decode_failure;
  mediastatus result = media_ok;
  if(id == element_end) break;
  if(id == element_sce || id == element_lfe || id == element_cpe) {
   if(element >= layout->element_count || layout->elements[element] != (elementtype)id) return decode_failure;
   read_bits(&reader, 4);
   if(id == element_cpe) {
    result = decode_channel_pair(decoder, &reader, &decoder->channels[slot], &decoder->channels[slot + 1U]);
    slot += 2;
   } else {
    result = read_ics(decoder, &reader, &decoder->channels[slot], false);
    if(result == media_ok) dequantize(decoder, &decoder->channels[slot]);
    slot += 1;
   }
   element++;
  } else if(id == element_dse) {
   read_bits(&reader, 4);
   const bool align = read_bits(&reader, 1) != 0;
   uint32_t count = read_bits(&reader, 8);
   if(count == 255) count += read_bits(&reader, 8);
   if(align) reader.position = (reader.position + 7U) & ~(size_t)7;
   result = skip_bits(&reader, (size_t)count * 8U);
  } else if(id == element_pce) {
   result = skip_pce(&reader);
  } else if(id == element_fil) {
   result = skip_fill(&reader);
  } else {
   return no_source;
  }
  if(result != media_ok) return result;
 }
 if(element != layout->element_count || slot != decoder->config.channels) return decode_failure;
 for(uint32_t index = 0; index < decoder->config.channels; ++index) {
  chan *channel = &decoder->channels[index];
  if(channel->tns_present) apply_tns(channel);
  filterbank(decoder, channel);
  const uint32_t output = layout->output_index[index];
  if(decoder->config.channels == 2) store_pcm(decoder->frame, pcm + output, 2);
  else store_pcm(decoder->frame, pcm + output, decoder->config.channels);
 }
 return media_ok;
}
