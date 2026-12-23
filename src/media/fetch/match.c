// SPDX-License-Identifier: Apache-2.0
#include "catalog.h"
static void plain(strview in, char out[1025]) {
 static const char fold[] = "aaaaaaaceeeeiiiidnooooo ouuuuytsaaaaaaaceeeeiiiidnooooo ouuuuyty";
 size_t n = 0;
 for(size_t i = 0; i < in.size && n < 1024; ++i) {
  unsigned char c = asciilower((unsigned char)in.data[i]);
  const bool quote = c == 0xe2 && i + 1 < in.size && (unsigned char)in.data[i + 1] == 0x80;
  if(c == 0xc3 && i + 1 < in.size) c = (unsigned char)fold[in.data[++i] & 63];
  i += quote ? 2 : c == 0xc2;
  if(asciialnum(c) || (c >= 128 && c != 0xc2 && !quote)) out[n++] = (char)c;
  else if(n && out[n - 1] != ' ') out[n++] = ' ';
 }
 if(n && out[n - 1] == ' ') --n;
 out[n] = 0;
}
static bool contains(const char *text, const char *word) {
 const size_t n = strlen(word);
 for(const char *p = strstr(text, word); n && p; p = strstr(p + 1, word))
  if((p == text || p[-1] == ' ') && (!p[n] || p[n] == ' ')) return true;
 return false;
}
static unsigned versions(const char *text) {
 static const char *const labels[] = {"live", "remix", "cover", "acoustic", "instrumental", "karaoke", "demo", "slowed", "sped up", "extended mix", "orchestral", "reverb"};
 unsigned flags = 0;
 for(unsigned i = 0; i < _Countof(labels); ++i) flags |= (unsigned)contains(text, labels[i]) << i;
 return flags;
}
static strview base(strview title) {
 for(size_t i = 1; i < title.size; ++i)
  if(title.data[i] == '(' || title.data[i] == '[' || (i + 2 < title.size && !memcmp(title.data + i, " - ", 3))) return (strview){title.data, i};
 return title;
}
static strview artist(strview *names) {
 size_t n = 0;
 while(n < names->size && names->data[n] != ',' && names->data[n] != '&') ++n;
 const strview one = {names->data, n};
 n += n < names->size;
 *names = (strview){names->data + n, names->size - n};
 return one;
}
static bool credited(strview names, strview channel) {
 char ours[1025], theirs[1025];
 while(names.size) {
  plain(artist(&names), ours);
  const size_t n = strlen(ours);
  for(strview rest = channel; n && rest.size;) {
   plain(artist(&rest), theirs);
   if(!strncmp(theirs, ours, n) && (!theirs[n] || !strcmp(theirs + n, " topic"))) return true;
  }
 }
 return false;
}
const trackref *bestmatch(const trackref *target, const results *found, bool exact) {
 char title[1025], author[1025], theirs[1025], channel[1025], song[1025], other[1025];
 plain(target->title, title);
 plain(base(target->title), song);
 plain(target->author, author);
 if(!strcmp(author, "unknown artist")) *author = 0;
 const unsigned version = versions(title), allowed = version | versions(author);
 const int64_t slack = target->length_ms > 150000 ? target->length_ms / 10 : 15000;
 const trackref *best = nullptr;
 int most = -1;
 int64_t nearest = INT64_MAX;
 for(size_t i = 0; i < found->count; ++i) {
  const trackref *t = &found->tracks[i];
  const int64_t off = llabs(target->length_ms - t->length_ms);
  plain(t->title, theirs);
  plain(base(t->title), other);
  plain(t->author, channel);
  const int same = *title && !strcmp(title, theirs) ? 2 : contains(theirs, title);
  const bool close = same || (*song && !version && !strcmp(song, other));
  const int by = !strcmp(author, channel) ? 3 : contains(channel, author) || credited(target->author, t->author) ? 2 : contains(theirs, author);
  if(!exact && (off > slack || (*author && !by) || !close || (same < 2 && versions(theirs) & ~allowed))) continue;
  const int score = ((by > 2 ? 2 : by) * 3 + same) * 4 + by;
  if(score < most || (score == most && off >= nearest)) continue;
  best = t;
  most = score;
  nearest = off;
 }
 return best;
}
