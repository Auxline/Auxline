// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "catalog-state.h"
#include <string.h>
static void normalize(strview input, char output[1025]) {
 size_t n = 0;
 for(size_t i = 0; i < input.size && n < 1024; ++i) {
  unsigned char c = (unsigned char)input.data[i];
  if(c >= 'A' && c <= 'Z') c = (unsigned char)(c + 'a' - 'A');
  if((c >= 'a' && c <= 'z') || (ascii_digit(c)) || c >= 128) output[n++] = (char)c;
  else if(n && output[n - 1] != ' ') output[n++] = ' ';
 }
 if(n && output[n - 1] == ' ') --n;
 output[n] = 0;
}
static bool contains(const char *text, const char *label) {
 if(!*label) return false;
 const size_t n = strlen(label);
 for(const char *p = strstr(text, label); p; p = strstr(p + 1, label))
  if((p == text || p[-1] == ' ') && (!p[n] || p[n] == ' ')) return true;
 return false;
}
static unsigned versions(const char *text) {
 const char *labels[] = {"live", "remix", "cover", "acoustic", "instrumental", "karaoke", "demo", "slowed", "sped up", "radio edit", "extended mix", "orchestral", "reverb"};
 unsigned flags = 0;
 for(unsigned i = 0; i < _Countof(labels); ++i)
  if(contains(text, labels[i])) flags |= 1u << i;
 return flags;
}
static bool artist_match(strview original, const char *candidate) {
 size_t pos = 0;
 while(pos < original.size) {
  size_t end = pos;
  size_t sep = 2;
  while(end + 1 < original.size && !(original.data[end] == ',' && (original.data[end + 1] == ' ' || (end + 2 < original.size && (unsigned char)original.data[end + 1] == 0xC2 &&
                                                                                                     (unsigned char)original.data[end + 2] == 0xA0))))
   ++end;
  if(end + 1 == original.size) end = original.size;
  else if((unsigned char)original.data[end + 1] == 0xC2) sep = 3;
  char artist[1025];
  normalize((strview){original.data + pos, end - pos}, artist);
  const size_t n = strlen(artist);
  if(n && !strncmp(candidate, artist, n) && (!candidate[n] || !strcmp(candidate + n, " topic"))) return true;
  pos = end + sep;
 }
 return false;
}
const trackref *catalog_best_match(const trackref *target, const load_result_view *matches) {
 char title[1025], author[1025], cand_title[1025], cand_author[1025];
 normalize(target->title, title);
 normalize(target->author, author);
 if(!strcmp(author, "unknown artist")) author[0] = 0;
 unsigned allowed = 0;
 bool allowed_known = false;
 const trackref *best = nullptr;
 int best_score = -1;
 int64_t best_distance = INT64_MAX;
 for(size_t i = 0; i < matches->track_count; ++i) {
  const trackref *c = &matches->tracks[i];
  if((c->stream) || !c->identifier.size || !c->title.size) continue;
  const bool duration = target->length_ms > 0 && c->length_ms > 0;
  const int64_t distance = duration ? (target->length_ms > c->length_ms ? target->length_ms - c->length_ms : c->length_ms - target->length_ms) : 0;
  const int64_t tolerance = target->length_ms / 10 > 15000 ? target->length_ms / 10 : 15000;
  if(duration && distance > tolerance) continue;
  const bool comparable = (target->has_isrc) && (c->has_isrc) && target->isrc.size && c->isrc.size;
  const bool isrc = comparable && text_equal(target->isrc, c->isrc);
  if(comparable && !isrc) continue;
  normalize(c->title, cand_title);
  const int ts = *title && !strcmp(title, cand_title) ? 2 : contains(cand_title, title) ? 1 : 0;
  if(!isrc) {
   if(!ts) continue;
   if(ts == 1) {
    const unsigned flags = versions(cand_title);
    if(flags) {
     if(!allowed_known) {
      allowed = versions(title) | versions(author);
      allowed_known = true;
     }
     if(flags & ~allowed) continue;
    }
   }
  }
  int as = 0;
  if(*author) {
   normalize(c->author, cand_author);
   as = !strcmp(author, cand_author) ? 3 : contains(cand_author, author) || artist_match(target->author, cand_author) ? 2 : contains(cand_title, author) ? 1 : 0;
  }
  if(!isrc && *author && !as) continue;
  const int score = (((((isrc ? 1 : 0) * 3 + (as > 2 ? 2 : as)) * 3 + ts) * 4 + as) * 2) + (duration ? 1 : 0);
  if(score > best_score || (score == best_score && distance < best_distance)) {
   best = c;
   best_score = score;
   best_distance = distance;
  }
 }
 return best;
}
