// SPDX-License-Identifier: Apache-2.0
#include "filters.h"
typedef struct field {
 const char *name;
 size_t at;
 double min, max;
 float normal;
} field;
#define is(member) offsetof(fltset, member)
static const field fields[nfilters][9] = {
[lowfilter] = {{"smoothing", is(smoothing), .normal = 20}},
[verbflt] = {{"mix", is(reverb.mix), 0, 1, .25f}, {"decay", is(reverb.decay), .1, 10, 1.5f}, {"damping", is(reverb.damping), 0, 1, .5f}},
[mixfilter] = {{"leftToLeft", is(channelmix.ll), 0, 1, 1},
               {"leftToRight", is(channelmix.lr), 0, 1, 0},
               {"rightToLeft", is(channelmix.rl), 0, 1, 0},
               {"rightToRight", is(channelmix.rr), 0, 1, 1}},
[rotfilter] = {{"rotationHz", is(rotation), .normal = 0}},
[distflt] = {{"sinOffset", is(distortion.sinoffset), .normal = 0},
             {"sinScale", is(distortion.sinscale), .normal = 1},
             {"cosOffset", is(distortion.cosoffset), .normal = 0},
             {"cosScale", is(distortion.cosscale), .normal = 1},
             {"tanOffset", is(distortion.tanoffset), .normal = 0},
             {"tanScale", is(distortion.tanscale), .normal = 1},
             {"offset", is(distortion.offset), .normal = 0},
             {"scale", is(distortion.scale), .normal = 1}},
[vibfilter] = {{"frequency", is(vibrato.frequency), 0, 14, 2}, {"depth", is(vibrato.depth), 0, 1, .5f}},
[tremflt] = {{"frequency", is(tremolo.frequency), .normal = 2}, {"depth", is(tremolo.depth), 0, 1, .5f}},
[timeflt] = {{"speed", is(timescale.speed), .normal = 1}, {"pitch", is(timescale.pitch), .normal = 1}, {"rate", is(timescale.rate), .normal = 1}},
};
static float *slot(const fltset *v, const field *f) { return (float *)((char *)(uintptr_t)v + f->at); }
static bool number(const jval *value, double min, double max, float *out) {
 const double n = jnum(value);
 const bool ok = jisnum(value) && (min >= max || (n >= min && n <= max));
 if(ok) *out = (float)n;
 return ok;
}
fltset fltnone(void) {
 fltset v = {};
 for(size_t id = 0; id < nfilters; ++id)
  for(const field *f = fields[id]; f->name; ++f) *slot(&v, f) = f->normal;
 return v;
}
const char *readflt(const jval *filters, unsigned allowed, fltset *out) {
 static const char bad[] = "invalid filters";
 *out = fltnone();
 if(!jisobj(filters)) return bad;
 for(size_t id = 0; id < nfilters; ++id) {
  const jval *value = jget(filters, fltnames[id]);
  jval *entry;
  size_t i, n;
  if(value && !(allowed & 1U << id)) return "player patch sets a disabled filter";
  if(!value || jisnull(value)) continue;
  if(id == eqfilter ? !jisarr(value) : !jisobj(value)) return bad;
  jarreach(value, i, n, entry) {
   const jval *band = jget(entry, "band"), *gain = jget(entry, "gain");
   if(!jisuint(band) || juintv(band) >= eqbands || (gain && !number(gain, -0.25, 1, &out->gains[juintv(band)]))) return bad;
  }
  for(const field *f = fields[id]; f->name; ++f) {
   const jval *given = jget(value, f->name);
   if(given && !number(given, f->min, f->max, slot(out, f))) return bad;
  }
  out->present |= 1U << id;
 }
 if(out->reverb.mix <= 0) out->present &= ~(1U << verbflt);
 const fxtime t = out->timescale;
 const float step = t.pitch * t.rate, tempo = t.speed / t.pitch;
 const bool moving = out->vibrato.frequency > 0 && out->tremolo.frequency > 0;
 return moving && t.speed > 0 && t.pitch > 0 && step >= .25f && step <= 4 && tempo >= .25f && tempo <= 4 ? nullptr : bad;
}
void addflt(json *b, const fltset *v) {
 const char *comma = "";
 add(b, "{");
 for(size_t id = 0; id < nfilters; ++id) {
  const char *inner = "";
  if(!(v->present & 1U << id)) continue;
  add(b, "%s\"%s\":%s", comma, fltnames[id], id == eqfilter ? "[" : "{");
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
