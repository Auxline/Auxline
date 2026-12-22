// SPDX-License-Identifier: Apache-2.0
#include "lc.h"
#include "tables.h"
#include "bytes.h"
#include "../../audio/vec.h"
#include <math.h>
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
static constexpr size_t powsize = (1U << (12U + 1U)) + aac_max_pulses * ((1U << 4U) - 1U);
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
 elementtype elements[4];
 uint8_t output_index[aac_ch_max];
} channellayout;
static const channellayout layouts[aac_ch_max + 1] = {
{},
{1, {element_sce}, {0}},
{1, {element_cpe}, {0, 1}},
{2, {element_sce, element_cpe}, {1, 0, 2}},
{3, {element_sce, element_cpe, element_sce}, {2, 0, 1, 3}},
{3, {element_sce, element_cpe, element_cpe}, {1, 0, 2, 3, 4}},
{4, {element_sce, element_cpe, element_cpe, element_lfe}, {1, 0, 2, 3, 4, 5}},
};
typedef struct huffprefix {
 int16_t next;
 uint8_t bits;
 uint8_t total;
} huffprefix;
typedef struct ffttab {
 float window[2][1024];
 float pre[2][512];
 float post[2][512];
 float twiddle[2][512];
 uint16_t bitrev[512];
} ffttab;
typedef struct tbl {
 huffprefix huffman[12][256];
 float pow43[2 * powsize - 1];
 float gain[256];
 int8_t unpacked[11][289][4];
 ffttab fft[2];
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
typedef struct pulsedata {
 uint32_t count;
 uint32_t next;
 uint32_t offset[aac_max_pulses];
 uint32_t amp[aac_max_pulses];
} pulsedata;
typedef struct chanpast {
 float overlap[1024];
 uint32_t previous_shape;
} chanpast;
typedef struct chan {
 icsinfo info;
 uint8_t codebook[8][aac_max_swb];
 int32_t scale[8][aac_max_swb];
 float coef[1024];
 bool tns_present;
 tnsdata tns;
} chan;
static thread_local chan work[aac_ch_max];
struct aacdecoder {
 aac_lc_config config;
 const channellayout *layout;
 uint32_t random_state;
 chanpast past[];
};
[[gnu::always_inline]] static inline uint64_t peek_bits(const bit_read *reader) {
 const size_t byte = reader->position >> 3U;
 const size_t size = reader->size_bits >> 3U;
 if(byte + 8 <= size) return read_be(reader->data + byte, 8) << (reader->position & 7U);
 uint8_t tail[8] = {};
 if(byte < size) memcpy(tail, reader->data + byte, size - byte);
 return read_be(tail, 8) << (reader->position & 7U);
}
static bool consumed(bit_read *reader, uint32_t count) {
 reader->position += count;
 if(reader->position <= reader->size_bits) return true;
 reader->overrun = true;
 reader->position = reader->size_bits;
 return false;
}
static uint32_t read_bits(bit_read *reader, uint32_t count) {
 const uint32_t value = (uint32_t)(peek_bits(reader) >> (64U - count));
 return consumed(reader, count) ? value : 0;
}
static int32_t read_tree(bit_read *reader, const int16_t *tree, const huffprefix *prefixes) {
 const uint64_t bits = peek_bits(reader);
 const huffprefix entry = prefixes[bits >> 56U];
 int32_t node = entry.next;
 uint32_t length = entry.bits;
 while(node >= 0) node = tree[node * 2 + (int32_t)((bits << length++) >> 63U)];
 return consumed(reader, length) ? -node - 1 : -1;
}
static void ffttabs(uint32_t size, float *cosine, float *sine, uint16_t *bitrev) {
 uint32_t bits = 0;
 while((1U << bits) < size) ++bits;
 for(uint32_t index = 0; index < size; ++index) {
  uint32_t reversed = 0;
  for(uint32_t bit = 0; bit < bits; ++bit) reversed |= ((index >> bit) & 1U) << (bits - 1U - bit);
  bitrev[index] = (uint16_t)reversed;
 }
 for(uint32_t half = 1; half < size; half <<= 1) {
  for(uint32_t index = 0; index < half; ++index) {
   const double angle = -2.0 * aac_pi * (double)(index * (size / half / 2U)) / (double)size;
   cosine[half - 1U + index] = (float)cos(angle);
   sine[half - 1U + index] = (float)sin(angle);
  }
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
  prefixes[prefix] = (huffprefix){node, bits, bits};
 }
}
static void windowtabs(ffttab *tab, uint32_t size, double alpha) {
 const uint32_t half = size / 2;
 for(uint32_t index = 0; index < size; ++index) tab->window[0][index] = (float)sin(aac_pi / (2.0 * size) * ((double)index + 0.5));
 kbd_window(tab->window[1], size, alpha);
 for(uint32_t index = 0; index < half; ++index) {
  const double a = -aac_pi * ((double)index + 0.25) / size, b = -aac_pi * (double)index / size;
  tab->pre[0][index] = (float)cos(a);
  tab->pre[1][index] = (float)sin(a);
  tab->post[0][index] = (float)cos(b);
  tab->post[1][index] = (float)sin(b);
 }
 ffttabs(half, tab->twiddle[0], tab->twiddle[1], tab->bitrev);
}
static void build_tables(void) {
 build_huff_prefixes(tables.huffman[0], aac_sf_tree);
 for(size_t index = 0; index < _Countof(aac_spectral_trees); ++index) build_huff_prefixes(tables.huffman[index + 1U], aac_spectral_trees[index]);
 for(int32_t index = 0; index < 256; ++index) tables.gain[index] = exp2f(0.25f * (float)(index - 100));
 for(int32_t codebook = 1; codebook <= 11; ++codebook) {
  const int32_t modulus = codebook <= 4 ? 3 : (codebook <= 6 ? 9 : (codebook <= 8 ? 8 : (codebook <= 10 ? 13 : 17)));
  const bool is_unsigned = codebook == 3 || codebook == 4 || codebook >= 7;
  const int32_t offset = is_unsigned ? 0 : modulus / 2;
  const int32_t count = codebook <= 4 ? 4 : 2;
  for(int32_t symbol = 0; symbol < 289; ++symbol) {
   for(int32_t value = 0, rest = symbol; value < count; ++value, rest /= modulus) tables.unpacked[codebook - 1][symbol][count - 1 - value] = (int8_t)(rest % modulus - offset);
  }
  for(uint32_t prefix = 0; prefix < 256 && is_unsigned; ++prefix) {
   huffprefix *entry = &tables.huffman[codebook][prefix];
   for(int32_t value = 0; value < count && entry->next < 0; ++value) entry->total += tables.unpacked[codebook - 1][-entry->next - 1][value] != 0;
  }
 }
 for(size_t index = 0; index < powsize; ++index) {
  tables.pow43[powsize - 1U - index] = -(float)pow((double)index, 4.0 / 3.0);
  tables.pow43[powsize - 1U + index] = (float)pow((double)index, 4.0 / 3.0);
 }
 windowtabs(&tables.fft[0], 1024, 4.0);
 windowtabs(&tables.fft[1], 128, 6.0);
}
static f8 splat(float v) { return (f8){v, v, v, v, v, v, v, v}; }
static void butterfly(f8 *topre, f8 *topim, f8 *botre, f8 *botim, f8 wr, f8 wi) {
 const f8 tr = *botre * wr - *botim * wi;
 const f8 ti = *botre * wi + *botim * wr;
 *botre = *topre - tr;
 *botim = *topim - ti;
 *topre += tr;
 *topim += ti;
}
static void transpose(f8 rows[8], float *target, const uint16_t *bitrev) {
 turn4(rows);
 turn4(rows + 4);
 for(uint32_t column = 0; column < 4; ++column) {
  store8(target + bitrev[column], __builtin_shufflevector(rows[column], rows[column + 4U], 0, 1, 2, 3, 8, 9, 10, 11));
  store8(target + bitrev[column + 4U], __builtin_shufflevector(rows[column], rows[column + 4U], 4, 5, 6, 7, 12, 13, 14, 15));
 }
}
static void overlapadd(float *output, uint32_t position, f8 forward, f8 backward, const float *rise, const float *fall, float *overlap) {
 const f8 lanes[2] = {__builtin_shufflevector(forward, backward, 0, 15, 1, 14, 2, 13, 3, 12), __builtin_shufflevector(forward, backward, 4, 11, 5, 10, 6, 9, 7, 8)};
 for(uint32_t half = 0; half < 2; ++half, position += 8) {
  if(!overlap) {
   store8(output + position, lanes[half]);
  } else if(position < 1024) {
   const f8 windowed = lanes[half] * load8(rise + position);
   store8(output + position, windowed + load8(overlap + position));
  } else {
   const f8 window = load8(fall + 2040U - position);
   store8(overlap + position - 1024U, lanes[half] * __builtin_shufflevector(window, window, 7, 6, 5, 4, 3, 2, 1, 0));
  }
 }
}
static void imdct(const float *input, float *output, uint32_t half_length, const float *rise, const float *fall, float *overlap) {
 const ffttab *tab = &tables.fft[half_length != 1024];
 const float *twre = tab->twiddle[0];
 const float *twim = tab->twiddle[1];
 const uint32_t quarter = half_length / 2U;
 const uint32_t eighth = quarter / 8U;
 alignas(32) float re[512];
 alignas(32) float im[512];
 static const uint8_t reversed[8] = {0, 4, 2, 6, 1, 5, 3, 7};
 for(uint32_t base = 0; base < eighth; base += 8) {
  f8 rowsre[8];
  f8 rowsim[8];
  for(uint32_t row = 0; row < 8; ++row) {
   const uint32_t index = reversed[row] * eighth + base;
   const f8 x = __builtin_shufflevector(load8(input + 2U * index), load8(input + 2U * index + 8U), 0, 2, 4, 6, 8, 10, 12, 14);
   const f8 y = __builtin_shufflevector(load8(input + half_length - 16U - 2U * index), load8(input + half_length - 8U - 2U * index), 15, 13, 11, 9, 7, 5, 3, 1);
   const f8 cosine = load8(tab->pre[0] + index);
   const f8 sine = load8(tab->pre[1] + index);
   rowsre[row] = x * cosine - y * sine;
   rowsim[row] = x * sine + y * cosine;
  }
  for(uint32_t row = 0; row < 8; row += 2) butterfly(&rowsre[row], &rowsim[row], &rowsre[row + 1U], &rowsim[row + 1U], splat(twre[0]), splat(twim[0]));
  for(uint32_t row = 0; row < 8; row += row & 1U ? 3 : 1) {
   butterfly(&rowsre[row], &rowsim[row], &rowsre[row + 2U], &rowsim[row + 2U], splat(twre[1U + (row & 1U)]), splat(twim[1U + (row & 1U)]));
  }
  for(uint32_t row = 0; row < 4; ++row) butterfly(&rowsre[row], &rowsim[row], &rowsre[row + 4U], &rowsim[row + 4U], splat(twre[3U + row]), splat(twim[3U + row]));
  transpose(rowsre, re, tab->bitrev + base);
  transpose(rowsim, im, tab->bitrev + base);
 }
 uint32_t half = 8;
 for(; half * 2U < quarter; half *= 4) {
  for(uint32_t start = 0; start < quarter; start += half * 4U) {
   for(uint32_t index = start; index < start + half; index += 8) {
    f8 lanesre[4];
    f8 lanesim[4];
    for(uint32_t lane = 0; lane < 4; ++lane) {
     lanesre[lane] = load8(re + index + lane * half);
     lanesim[lane] = load8(im + index + lane * half);
    }
    const f8 wr = load8(twre + half - 1U + index - start);
    const f8 wi = load8(twim + half - 1U + index - start);
    butterfly(&lanesre[0], &lanesim[0], &lanesre[1], &lanesim[1], wr, wi);
    butterfly(&lanesre[2], &lanesim[2], &lanesre[3], &lanesim[3], wr, wi);
    butterfly(&lanesre[0], &lanesim[0], &lanesre[2], &lanesim[2], load8(twre + 2U * half - 1U + index - start), load8(twim + 2U * half - 1U + index - start));
    butterfly(&lanesre[1], &lanesim[1], &lanesre[3], &lanesim[3], load8(twre + 3U * half - 1U + index - start), load8(twim + 3U * half - 1U + index - start));
    for(uint32_t lane = 0; lane < 4; ++lane) {
     store8(re + index + lane * half, lanesre[lane]);
     store8(im + index + lane * half, lanesim[lane]);
    }
   }
  }
 }
 for(uint32_t index = 0; index < quarter - half; index += 8) {
  f8 topre = load8(re + index);
  f8 topim = load8(im + index);
  f8 botre = load8(re + index + half);
  f8 botim = load8(im + index + half);
  butterfly(&topre, &topim, &botre, &botim, load8(twre + half - 1U + index), load8(twim + half - 1U + index));
  store8(re + index, topre);
  store8(im + index, topim);
  store8(re + index + half, botre);
  store8(im + index + half, botim);
 }
 const f8 scale = splat(1.0f / (float)half_length);
 const uint32_t middle = quarter / 2U;
 for(uint32_t front = 0; front < middle; front += 8) {
  const uint32_t back = quarter - 8U - front;
  f8 even[2];
  f8 odd[2];
  for(uint32_t side = 0; side < 2; ++side) {
   const uint32_t index = side ? back : front;
   const f8 r = load8(re + index), i = load8(im + index), c = load8(tab->post[0] + index), s = load8(tab->post[1] + index);
   const f8 x = r * c - i * s;
   const f8 y = r * s + i * c;
   even[side] = x * scale;
   odd[side] = -y * scale;
  }
  overlapadd(output, 2U * (middle - 8U - front), even[1], odd[0], rise, fall, overlap);
  overlapadd(output, quarter + 2U * front, -odd[0], -even[1], rise, fall, overlap);
  overlapadd(output, quarter + 2U * back, -odd[1], -even[0], rise, fall, overlap);
  overlapadd(output, 3U * quarter + 2U * front, -even[0], -odd[1], rise, fall, overlap);
 }
}
static void filterbank(const chan *channel, chanpast *past, float *output) {
 const icsinfo *info = &channel->info;
 float frame[2048];
 const float *long_previous = tables.fft[0].window[past->previous_shape];
 const float *long_current = tables.fft[0].window[info->window_shape];
 const float *short_previous = tables.fft[1].window[past->previous_shape];
 const float *short_current = tables.fft[1].window[info->window_shape];
 if(info->window_sequence == aac_eight_short) {
  float buffer[256];
  memset(frame, 0, sizeof(frame));
  for(uint32_t window = 0; window < 8; ++window) {
   imdct(channel->coef + window * 128U, buffer, 128, nullptr, nullptr, nullptr);
   const float *left = window == 0 ? short_previous : short_current;
   float *target = frame + 448U + window * 128U;
   for(uint32_t index = 0; index < 128; ++index) {
    target[index] += buffer[index] * left[index];
    target[128U + index] += buffer[128U + index] * short_current[127U - index];
   }
  }
 } else {
  if(!info->window_sequence) {
   imdct(channel->coef, output, 1024, long_previous, long_current, past->overlap);
   past->previous_shape = info->window_shape;
   return;
  }
  imdct(channel->coef, frame, 1024, nullptr, nullptr, nullptr);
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
  output[index] = frame[index] + past->overlap[index];
  past->overlap[index] = frame[1024U + index];
 }
 past->previous_shape = info->window_shape;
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
[[gnu::always_inline]] static inline bool readband(bit_read *reader, float *target, uint32_t first, uint32_t width, float gain, uint8_t codebook, pulsedata *pulses, uint32_t count,
                                                   bool is_unsigned) {
 const int16_t *tree = aac_spectral_trees[codebook - 1U];
 const huffprefix *prefixes = tables.huffman[codebook];
 const int8_t (*unpacked)[4] = tables.unpacked[codebook - 1U];
 const bool pulsed = pulses->count != 0;
 const bool zeroruns = tree[0] < 0 && !pulsed;
 uint64_t bits = peek_bits(reader);
 uint32_t used = 0;
 for(uint32_t index = 0; index < width; index += count) {
  if(used > 32) {
   reader->position += used;
   bits = peek_bits(reader);
   used = 0;
  }
  const uint32_t run = zeroruns ? (uint32_t)__builtin_clzll(bits | 1ULL << 39U) : 0;
  if(run > 3) {
   const uint32_t skipped = run < (width - index) / count ? run : (width - index) / count;
   index += (skipped - 1U) * count;
   bits <<= skipped;
   used += skipped;
   continue;
  }
  const huffprefix entry = prefixes[bits >> 56U];
  int32_t node = entry.next;
  uint32_t length = entry.bits;
  uint32_t total = entry.total;
  if(node >= 0) {
   while(node >= 0) node = tree[node * 2 + (int32_t)((bits << length++) >> 63U)];
   total = length;
   for(uint32_t value = 0; value < count && is_unsigned; ++value) total += unpacked[-node - 1][value] != 0;
  }
  const int8_t *packed = unpacked[-node - 1];
  int32_t values[4];
  for(uint32_t value = 0, signpos = length; value < count; ++value) {
   values[value] = packed[value];
   if(!is_unsigned) continue;
   const uint32_t nonzero = values[value] != 0;
   const int32_t sign = -(int32_t)((uint32_t)((bits << signpos) >> 63U) & nonzero);
   values[value] = (values[value] ^ sign) - sign;
   signpos += nonzero;
  }
  bits <<= total;
  used += total;
  if(codebook == 11 && (abs(values[0]) == 16 || abs(values[1]) == 16)) {
   reader->position += used;
   for(uint32_t value = 0; value < count; ++value) {
    if(abs(values[value]) != 16) continue;
    const uint64_t escape = peek_bits(reader);
    const uint32_t ones = (uint32_t)__builtin_clzll(~escape | 1U);
    if(ones > 8) return false;
    const int32_t escaped = (int32_t)((16U << ones) + (uint32_t)((escape << (ones + 1U)) >> (60U - ones)));
    values[value] = values[value] < 0 ? -escaped : escaped;
    reader->position += 2U * ones + 5U;
   }
   bits = peek_bits(reader);
   used = 0;
  }
  for(uint32_t value = 0; value < count; ++value) {
   for(; pulsed && pulses->next < pulses->count && pulses->offset[pulses->next] <= first + index + value; ++pulses->next) {
    if(pulses->offset[pulses->next] == first + index + value) values[value] += values[value] > 0 ? (int32_t)pulses->amp[pulses->next] : -(int32_t)pulses->amp[pulses->next];
   }
   target[index + value] = tables.pow43[powsize - 1U + (size_t)values[value]] * gain;
  }
 }
 reader->position += used;
 return reader->position <= reader->size_bits;
}
static mediastatus read_spectral(bit_read *reader, chan *channel, pulsedata *pulses) {
 const icsinfo *info = &channel->info;
 memset(channel->coef, 0, sizeof(channel->coef));
 uint32_t window_start = 0;
 for(uint32_t group = 0; group < info->window_groups; ++group) {
  for(uint32_t band = 0; band < info->max_sfb; ++band) {
   const uint8_t codebook = channel->codebook[group][band];
   if(codebook == aac_zero_hcb || codebook >= aac_noise_hcb) continue;
   const uint32_t first = info->swb[band];
   const uint32_t width = info->swb[band + 1U] - first;
   const float gain = tables.gain[channel->scale[group][band]];
   for(uint32_t window = window_start; window < window_start + info->win_group_len[group]; ++window) {
    float *target = channel->coef + window * 128U + first;
    bool valid;
    if(codebook <= 2) valid = readband(reader, target, first, width, gain, codebook, pulses, 4, false);
    else if(codebook <= 4) valid = readband(reader, target, first, width, gain, codebook, pulses, 4, true);
    else if(codebook <= 6) valid = readband(reader, target, first, width, gain, codebook, pulses, 2, false);
    else if(codebook <= 10) valid = readband(reader, target, first, width, gain, codebook, pulses, 2, true);
    else valid = readband(reader, target, first, width, gain, 11, pulses, 2, true);
    if(!valid) return decode_failure;
   }
  }
  window_start += info->win_group_len[group];
 }
 return media_ok;
}
static mediastatus read_ics(aacdecoder *decoder, bit_read *reader, chan *channel, bool common_window) {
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
 pulsedata pulses = {};
 if(read_bits(reader, 1)) {
  if(channel->info.window_sequence == aac_eight_short) return decode_failure;
  pulses.count = read_bits(reader, 2) + 1U;
  const uint32_t start_band = read_bits(reader, 6);
  if(start_band >= channel->info.num_swb) return decode_failure;
  uint32_t offset = channel->info.swb[start_band];
  for(uint32_t index = 0; index < pulses.count; ++index) {
   offset += read_bits(reader, 5);
   if(offset >= 1024) return decode_failure;
   pulses.offset[index] = offset;
   pulses.amp[index] = read_bits(reader, 4);
  }
 }
 channel->tns_present = read_bits(reader, 1) != 0;
 if(channel->tns_present) {
  result = read_tns(reader, channel);
  if(result != media_ok) return result;
 }
 if(read_bits(reader, 1)) return no_source;
 if(reader->overrun) return decode_failure;
 return read_spectral(reader, channel, &pulses);
}
static float random_value(aacdecoder *decoder) {
 decoder->random_state = decoder->random_state * 1'664'525U + 1'013'904'223U;
 return (float)(int32_t)decoder->random_state;
}
static void fillnoise(aacdecoder *decoder, chan *channel) {
 const icsinfo *info = &channel->info;
 uint32_t window_start = 0;
 for(uint32_t group = 0; group < info->window_groups; ++group) {
  for(uint32_t band = 0; band < info->max_sfb; ++band) {
   if(channel->codebook[group][band] != aac_noise_hcb) continue;
   const uint32_t first = info->swb[band];
   const uint32_t last = info->swb[band + 1U];
   for(uint32_t window = 0; window < info->win_group_len[group]; ++window) {
    float *coef = channel->coef + (window_start + window) * 128U;
    float energy = 0.0f;
    for(uint32_t index = first; index < last; ++index) {
     const float value = random_value(decoder);
     coef[index] = value;
     energy += value * value;
    }
    const float gain = exp2f(0.25f * (float)channel->scale[group][band]) / sqrtf(energy);
    for(uint32_t index = first; index < last; ++index) coef[index] *= gain;
   }
  }
  window_start += info->win_group_len[group];
 }
}
static void apply_stereo(chan *left, chan *right, uint32_t ms_mask_present, const uint64_t ms_used[8]) {
 const icsinfo *info = &right->info;
 uint32_t window_start = 0;
 for(uint32_t group = 0; group < info->window_groups; ++group) {
  for(uint32_t band = 0; band < info->max_sfb; ++band) {
   const uint8_t left_codebook = left->codebook[group][band];
   const uint8_t right_codebook = right->codebook[group][band];
   const bool used = (ms_used[group] << band) >> 63U;
   const bool intensity = right_codebook > aac_noise_hcb;
   const bool scaled = intensity || (used && left_codebook == aac_noise_hcb && right_codebook == aac_noise_hcb);
   if(!scaled && (!used || left_codebook >= aac_noise_hcb || right_codebook >= aac_noise_hcb)) continue;
   float scale = scaled ? exp2f(0.25f * (float)(intensity ? -right->scale[group][band] : right->scale[group][band] - left->scale[group][band])) : 0.0f;
   if(intensity && (right_codebook == aac_intensity_hcb2) != (ms_mask_present == 1 && used)) scale = -scale;
   for(uint32_t window = window_start; window < window_start + info->win_group_len[group]; ++window) {
    float *l = left->coef + window * 128U;
    float *r = right->coef + window * 128U;
    for(uint32_t index = info->swb[band]; index < info->swb[band + 1U]; index += 4) {
     f4 mid, side;
     memcpy(&mid, l + index, sizeof mid);
     memcpy(&side, r + index, sizeof side);
     const f4 sum = mid + side, out = scaled ? mid * scale : mid - side;
     if(!scaled) memcpy(l + index, &sum, sizeof sum);
     memcpy(r + index, &out, sizeof out);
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
static mediastatus decode_channel_pair(aacdecoder *decoder, bit_read *reader, chan *left, chan *right) {
 const bool common_window = read_bits(reader, 1) != 0;
 uint32_t ms_mask_present = 0;
 uint64_t ms_used[8] = {};
 mediastatus result;
 if(common_window) {
  result = read_ics_info(reader, &decoder->config, &left->info);
  if(result != media_ok) return result;
  right->info = left->info;
  ms_mask_present = read_bits(reader, 2);
  if(ms_mask_present == 3) return decode_failure;
  for(uint32_t group = 0; group < left->info.window_groups && ms_mask_present; ++group) {
   ms_used[group] = ms_mask_present == 2 ? UINT64_MAX : peek_bits(reader);
   if(ms_mask_present == 1) consumed(reader, left->info.max_sfb);
  }
 }
 result = read_ics(decoder, reader, left, common_window);
 if(result != media_ok) return result;
 result = read_ics(decoder, reader, right, common_window);
 if(result != media_ok) return result;
 fillnoise(decoder, left);
 fillnoise(decoder, right);
 if(common_window) apply_stereo(left, right, ms_mask_present, ms_used);
 return media_ok;
}
mediastatus aac_lc_asc(const uint8_t *config, size_t config_size, aac_lc_config *parsed) {
 if(config_size < 2) return decode_failure;
 bit_read reader = {config, config_size * 8U, 0, false};
 if(read_bits(&reader, 5) != 2) return no_source;
 const uint32_t rate_index = read_bits(&reader, 4);
 const uint32_t channels = read_bits(&reader, 4);
 if(rate_index >= _Countof(aac_sample_rates) || !channels || channels > aac_ch_max) return no_source;
 if(read_bits(&reader, 1) || read_bits(&reader, 1) || read_bits(&reader, 1)) return no_source;
 if(reader.overrun) return decode_failure;
 if(reader.size_bits - reader.position >= 16 && read_bits(&reader, 11) == 0x2B7 && read_bits(&reader, 5) == 5 && (reader.position == reader.size_bits || read_bits(&reader, 1)))
  return no_source;
 *parsed = (aac_lc_config){.rate_index = rate_index, .sample_rate = aac_sample_rates[rate_index], .channels = channels};
 return media_ok;
}
aacdecoder *aac_lc_create(const aac_lc_config *config) {
 call_once(&tables_once, build_tables);
 aacdecoder *decoder = calloc(1, sizeof(aacdecoder) + (size_t)config->channels * sizeof(chanpast));
 if(!decoder) return nullptr;
 decoder->config = *config;
 decoder->layout = &layouts[config->channels];
 decoder->random_state = 0x1F2E3D4C;
 return decoder;
}
static float clip16(float sample) { return fminf(fmaxf(nearbyintf(sample), -32768.0f), 32767.0f) + 0.0f; }
mediastatus aac_lc_decode(aacdecoder *decoder, const uint8_t *payload, size_t payload_size, float *pcm) {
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
    result = decode_channel_pair(decoder, &reader, &work[slot], &work[slot + 1U]);
    slot += 2;
   } else {
    result = read_ics(decoder, &reader, &work[slot], false);
    if(result == media_ok) fillnoise(decoder, &work[slot]);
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
 float frame[2][1024];
 for(uint32_t index = 0; index < decoder->config.channels; ++index) {
  chan *channel = &work[index];
  if(channel->tns_present) apply_tns(channel);
  float *output = frame[index & 1U];
  filterbank(channel, &decoder->past[index], output);
  if(decoder->config.channels == 2) continue;
  for(uint32_t sample = 0; sample < aac_frame_samples; ++sample) pcm[sample * decoder->config.channels + layout->output_index[index]] = clip16(output[sample]);
 }
 if(decoder->config.channels == 2) {
  for(uint32_t sample = 0; sample < aac_frame_samples; ++sample) {
   pcm[2U * sample] = clip16(frame[0][sample]);
   pcm[2U * sample + 1U] = clip16(frame[1][sample]);
  }
 }
 return media_ok;
}
