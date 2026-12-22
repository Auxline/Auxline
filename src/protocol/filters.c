// SPDX-License-Identifier: Apache-2.0
#include "filters.h"
#include <float.h>
typedef struct field {
 const char *name;
 size_t at;
 double min, max;
 float normal;
} field;
#define is(member) offsetof(filterset, member)
static const field fields[filtercount][9] = {
[lowfilter] = {{"smoothing", is(smoothing), .normal = 20}},
[verbfilter] = {{"mix", is(reverb.mix), 0, 1, .25f}, {"decay", is(reverb.decay), .1, 10, 1.5f}, {"damping", is(reverb.damping), 0, 1, .5f}},
[mixfilter] = {{"leftToLeft", is(channelmix.ll), 0, 1, 1},
               {"leftToRight", is(channelmix.lr), 0, 1, 0},
               {"rightToLeft", is(channelmix.rl), 0, 1, 0},
               {"rightToRight", is(channelmix.rr), 0, 1, 1}},
[rotfilter] = {{"rotationHz", is(rotation), .normal = 0}},
[distfilter] = {{"sinOffset", is(distortion.sinoffset), .normal = 0},
                {"sinScale", is(distortion.sinscale), .normal = 1},
                {"cosOffset", is(distortion.cosoffset), .normal = 0},
                {"cosScale", is(distortion.cosscale), .normal = 1},
                {"tanOffset", is(distortion.tanoffset), .normal = 0},
                {"tanScale", is(distortion.tanscale), .normal = 1},
                {"offset", is(distortion.offset), .normal = 0},
                {"scale", is(distortion.scale), .normal = 1}},
[vibfilter] = {{"frequency", is(vibrato.frequency), 0, 14, 2}, {"depth", is(vibrato.depth), 0, 1, .5f}},
[tremfilter] = {{"frequency", is(tremolo.frequency), .normal = 2}, {"depth", is(tremolo.depth), 0, 1, .5f}},
[timefilter] = {{"speed", is(timescale.speed), .normal = 1}, {"pitch", is(timescale.pitch), .normal = 1}, {"rate", is(timescale.rate), .normal = 1}},
};
static float *slot(const filterset *v, const field *f) { return (float *)((char *)(uintptr_t)v + f->at); }
static bool number(const yyjson_val *value, double min, double max, float *out) {
 const double n = yyjson_get_num(value);
 const bool ok = yyjson_is_num(value) && fabs(n) <= (double)FLT_MAX && (min >= max || (n >= min && n <= max));
 if(ok) *out = (float)n;
 return ok;
}
filterset filtersnone(void) {
 filterset v = {};
 for(size_t id = 0; id < filtercount; ++id)
  for(const field *f = fields[id]; f->name; ++f) *slot(&v, f) = f->normal;
 return v;
}
const char *readfilters(const yyjson_val *filters, unsigned allowed, filterset *out) {
 static const char bad[] = "invalid filters";
 *out = filtersnone();
 if(!yyjson_is_obj(filters)) return bad;
 for(size_t id = 0; id < filtercount; ++id) {
  const yyjson_val *value = yyjson_obj_get(filters, filternames[id]);
  yyjson_val *entry;
  size_t i, n;
  if(value && !(allowed & 1U << id)) return "player patch sets a disabled filter";
  if(!value || yyjson_is_null(value)) continue;
  if(id == eqfilter ? !yyjson_is_arr(value) : !yyjson_is_obj(value)) return bad;
  yyjson_arr_foreach(value, i, n, entry) {
   const yyjson_val *band = yyjson_obj_get(entry, "band"), *gain = yyjson_obj_get(entry, "gain");
   if(!yyjson_is_uint(band) || yyjson_get_uint(band) >= eqbands || (gain && !number(gain, -0.25, 1, &out->gains[yyjson_get_uint(band)]))) return bad;
  }
  for(const field *f = fields[id]; f->name; ++f) {
   const yyjson_val *given = yyjson_obj_get(value, f->name);
   if(given && !number(given, f->min, f->max, slot(out, f))) return bad;
  }
  out->present |= 1U << id;
 }
 if(out->smoothing <= 1) out->present &= ~(1U << lowfilter);
 if(out->reverb.mix <= 0) out->present &= ~(1U << verbfilter);
 const fxtime t = out->timescale;
 const float step = t.pitch * t.rate, tempo = t.speed / t.pitch;
 const bool moving = out->vibrato.depth > 0 && out->vibrato.frequency > 0 && out->tremolo.depth > 0 && out->tremolo.frequency > 0;
 return moving && t.speed > 0 && t.pitch > 0 && step >= .25f && step <= 4 && tempo >= .25f && tempo <= 4 ? nullptr : bad;
}
void addfilters(json *b, const filterset *v) {
 const char *comma = "";
 add(b, "{");
 for(size_t id = 0; id < filtercount; ++id) {
  const char *inner = "";
  if(!(v->present & 1U << id)) continue;
  add(b, "%s\"%s\":%s", comma, filternames[id], id == eqfilter ? "[" : "{");
  for(size_t i = 0; id == eqfilter && i < eqbands; ++i) {
   if(v->gains[i] == 0) continue;
   add(b, "%s{\"band\":%zu,\"gain\":%.9g}", inner, i, (double)v->gains[i]);
   inner = ",";
  }
  for(const field *f = fields[id]; f->name; ++f) {
   add(b, "%s\"%s\":%.9g", inner, f->name, (double)*slot(v, f));
   inner = ",";
  }
  add(b, id == eqfilter ? "]" : "}");
  comma = ",";
 }
 add(b, "}");
}
