// SPDX-License-Identifier: Apache-2.0
#include "filters.h"
#include "response-writer.h"
#include "filter-names.h"
#include "../media/media.h"
#include <ctype.h>
#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
static bool read_number(const yyjson_val *value, double *result) {
 double number;
 if(yyjson_is_num(value)) {
  number = yyjson_get_num(value);
 } else if(yyjson_is_str(value)) {
  const char *const text = yyjson_get_str(value);
  const size_t length = yyjson_get_len(value);
  char *end = nullptr;
  number = strtod(text, &end);
  if(end == text) return false;
  const char *const limit = text + length;
  while(end < limit && isspace((unsigned char)*end)) ++end;
  if(end != limit) return false;
 } else {
  return false;
 }
 if(!isfinite(number)) return false;
 *result = number;
 return true;
}
static bool parse_number(const yyjson_val *value, double minimum, double maximum, float *result) {
 double number;
 if(!read_number(value, &number) || number < -(double)FLT_MAX || number > (double)FLT_MAX || (minimum < maximum && (number < minimum || number > maximum))) return false;
 *result = (float)number;
 return true;
}
typedef struct filter_field {
 const char *name;
 size_t length, offset;
 double min, max;
 float normal;
} filter_field;
#define field_default(key, member, min, max, value) {key, sizeof(key) - 1, offsetof(filter_values, member), min, max, value}
#define field_def(key, member, min, max) field_default(key, member, min, max, 0.0F)
static bool parse_fields(const yyjson_val *value, filter_patch *patch, const filter_field *fields, bool compat) {
 yyjson_obj_iter iterator = yyjson_obj_iter_with(value);
 yyjson_val *key;
 while((key = yyjson_obj_iter_next(&iterator))) {
  const filter_field *field = fields;
  while(field->name && !yyjson_equals_strn(key, field->name, field->length)) ++field;
  if(field->name ? !parse_number(yyjson_obj_iter_get_val(key), field->min, field->max, (float *)((char *)&patch->values + field->offset)) : !compat) return false;
 }
 return true;
}
static const struct {
 enum filter_id id;
 const filter_field *fields;
} specs[] = {
{low_filter, (const filter_field[]){field_default("smoothing", smoothing, 0.0, 0.0, 20.0F), {}}},
{verb_filter,
 (const filter_field[]){
 field_default("mix", reverb.mix, 0.0, 1.0, 0.25F), field_default("decay", reverb.decay, 0.1, 10.0, 1.5F), field_default("damping", reverb.damping, 0.0, 1.0, 0.5F), {}}},
{mix_filter, (const filter_field[]){field_default("leftToLeft", channel_mix.left_to_left, 0.0, 1.0, 1.0F),
                                    field_def("leftToRight", channel_mix.left_to_right, 0.0, 1.0),
                                    field_def("rightToLeft", channel_mix.right_to_left, 0.0, 1.0),
                                    field_default("rightToRight", channel_mix.right_to_right, 0.0, 1.0, 1.0F),
                                    {}}},
{rot_filter, (const filter_field[]){field_def("rotationHz", rotation, 0.0, 0.0), {}}},
{dist_filter, (const filter_field[]){field_def("sinOffset", distortion.sin_offset, -1000.0, 1000.0),
                                     field_default("sinScale", distortion.sin_scale, -1000.0, 1000.0, 1.0F),
                                     field_def("cosOffset", distortion.cos_offset, -1000.0, 1000.0),
                                     field_default("cosScale", distortion.cos_scale, -1000.0, 1000.0, 1.0F),
                                     field_def("tanOffset", distortion.tan_offset, -1000.0, 1000.0),
                                     field_default("tanScale", distortion.tan_scale, -1000.0, 1000.0, 1.0F),
                                     field_def("offset", distortion.offset, -1000.0, 1000.0),
                                     field_default("scale", distortion.scale, -1000.0, 1000.0, 1.0F),
                                     {}}},
{vib_filter, (const filter_field[]){field_default("frequency", vibrato.frequency, 0.0, 14.0, 2.0F), field_default("depth", vibrato.depth, 0.0, 1.0, 0.5F), {}}},
{time_filter,
 (const filter_field[]){field_def("speed", timescale.speed, 0.0, 0.0), field_def("pitch", timescale.pitch, 0.0, 0.0), field_def("rate", timescale.rate, 0.0, 0.0), {}}},
{trem_filter, (const filter_field[]){field_default("frequency", tremolo.frequency, 0.0, 0.0, 2.0f), field_default("depth", tremolo.depth, 0.0, 0.0, 0.5f), {}}},
};
static filters_status parse_object(const yyjson_val *value, filter_patch *patch, enum filter_id kind, const filter_field *fields, bool compat) {
 const bool present = !yyjson_is_null(value);
 if(kind == time_filter && !present) patch->values.present &= (uint16_t)~(1U << kind);
 if(!present) return filters_ok;
 if(!yyjson_is_obj(value)) return filters_invalid;
 if(kind != time_filter && kind != rot_filter)
  for(const filter_field *f = fields; f->name; ++f) *(float *)((char *)&patch->values + f->offset) = f->normal;
 if(!parse_fields(value, patch, fields, compat)) return filters_invalid;
 if((kind == low_filter && patch->values.smoothing <= 1.0f) || (kind == verb_filter && patch->values.reverb.mix <= 0.0f)) patch->values.present &= (uint16_t)~(1U << kind);
 else patch->values.present |= (uint16_t)(1U << kind);
 if(kind == vib_filter && patch->values.vibrato.depth > 0.0f && patch->values.vibrato.frequency <= 0.0f) return filters_invalid;
 if(kind == time_filter && !ts_valid(patch->values.timescale)) return filters_invalid;
 if(kind == trem_filter && !valid_modulation(patch->values.tremolo.frequency, patch->values.tremolo.depth)) return filters_invalid;
 return filters_ok;
}
#undef field_def
#undef field_default
static filters_status parse_equalizer(const yyjson_val *value, filter_patch *patch) {
 if(!yyjson_is_arr(value) || yyjson_arr_size(value) > eq_bands) return filters_invalid;
 patch->values.present |= 1U << eq_filter;
 yyjson_arr_iter iterator = yyjson_arr_iter_with(value);
 yyjson_val *entry;
 while((entry = yyjson_arr_iter_next(&iterator))) {
  if(!yyjson_is_obj(entry)) return filters_invalid;
  const yyjson_val *band_value = yyjson_obj_get(entry, "band");
  const yyjson_val *gain_value = yyjson_obj_get(entry, "gain");
  const double band_number = yyjson_get_num(band_value);
  if(!yyjson_is_int(band_value) || band_number < 0.0 || band_number >= (double)eq_bands) return filters_invalid;
  float gain = 0.0f;
  if(gain_value && !parse_number(gain_value, -0.25, 1.0, &gain)) return filters_invalid;
  yyjson_obj_iter fields = yyjson_obj_iter_with(entry);
  yyjson_val *key;
  while((key = yyjson_obj_iter_next(&fields)))
   if(!yyjson_equals_str(key, "band") && !yyjson_equals_str(key, "gain")) return filters_invalid;
  patch->values.gains[(size_t)band_number] = gain;
 }
 return filters_ok;
}
filters_status filters_parse(const yyjson_val *root, filter_patch *patch, bool compat) {
 if(!yyjson_is_obj(root)) return filters_invalid;
 *patch = (filter_patch){.values = {
                         .timescale = {.speed = 1.0f, .pitch = 1.0f, .rate = 1.0f},
                         .smoothing = 20.0f,
                         .channel_mix = {.left_to_left = 1.0f, .right_to_right = 1.0f},
                         .vibrato = {.frequency = 2.0f, .depth = 0.5f},
                         .tremolo = {.frequency = 2.0f, .depth = 0.5f},
                         .distortion = {.sin_scale = 1.0f, .cos_scale = 1.0f, .tan_scale = 1.0f, .scale = 1.0f},
                         }};
 const yyjson_val *filters = yyjson_obj_get(root, "filters");
 if(!filters) return filters_ok;
 if(!yyjson_is_obj(filters)) return filters_invalid;
 patch->present = true;
 yyjson_obj_iter iterator = yyjson_obj_iter_with(filters);
 yyjson_val *key;
 while((key = yyjson_obj_iter_next(&iterator))) {
  size_t i = 0;
  while(i < filter_count && !yyjson_equals_str(key, filter_names[i])) ++i;
  if(i == filter_count) return filters_unsupported;
  patch->requested |= 1U << i;
  const yyjson_val *value = yyjson_obj_iter_get_val(key);
  size_t slot = 0;
  while(slot < _Countof(specs) && specs[slot].id != i) ++slot;
  const filters_status status = i == eq_filter ? parse_equalizer(value, patch) : parse_object(value, patch, specs[slot].id, specs[slot].fields, compat);
  if(status != filters_ok) return status;
 }
 return filters_ok;
}
bool append_filters(jsonreply *buffer, const plr *player) {
 if(!byte(buffer, '{')) return false;
 bool comma = false;
 for(size_t i = 0; i < _Countof(specs); ++i) {
  const char *data = (const char *)&player->filters;
  if(!(player->filters.present & (1U << specs[i].id))) continue;
  if((comma && !byte(buffer, ',')) || !string(buffer, text_from(filter_names[specs[i].id])) || !lit(buffer, ":{")) return false;
  bool first = true;
  for(const filter_field *field = specs[i].fields; field->name; ++field) {
   if((!first && !byte(buffer, ',')) || !string(buffer, (strview){field->name, field->length}) || !byte(buffer, ':') ||
      !real_number(buffer, *(const float *)(data + field->offset)))
    return false;
   first = false;
  }
  if(!byte(buffer, '}')) return false;
  comma = true;
 }
 if(player->filters.present & (1U << eq_filter)) {
  if((comma && !byte(buffer, ',')) || !lit(buffer, "\"equalizer\":[")) return false;
  comma = false;
  for(size_t i = 0; i < eq_bands; ++i) {
   const float gain = player->filters.gains[i];
   if(gain == 0.0f) continue;
   if((comma && !byte(buffer, ',')) || !lit(buffer, "{\"band\":") || !unsigned_number(buffer, i) || !lit(buffer, ",\"gain\":") || !real_number(buffer, gain) || !byte(buffer, '}'))
    return false;
   comma = true;
  }
  if(!byte(buffer, ']')) return false;
 }
 return byte(buffer, '}');
}
bool filters_equal(const filter_values *a, const filter_values *b) {
 if(a->present != b->present) return false;
 for(size_t i = 0; i < _Countof(specs); ++i)
  for(const filter_field *f = specs[i].fields; f->name; ++f)
   if(*(const float *)((const char *)a + f->offset) != *(const float *)((const char *)b + f->offset)) return false;
 for(size_t i = 0; i < eq_bands; ++i)
  if(a->gains[i] != b->gains[i]) return false;
 return true;
}
