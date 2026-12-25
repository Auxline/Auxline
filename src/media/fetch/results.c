// SPDX-License-Identifier: Apache-2.0
#include "grow.h"
#include "results.h"
typedef struct block {
 struct block *next;
 size_t cap, used;
 alignas(trackopt) char data[];
} block;
static void *room(results *r, size_t size) {
 block *b = r->blocks;
 size = (size + alignof(trackopt) - 1) & ~(alignof(trackopt) - 1);
 if(!b || size > b->cap - b->used) {
  const size_t cap = size > 4096 ? size : 4096;
  b = malloc(sizeof(*b) + cap);
  *b = (block){.next = r->blocks, .cap = cap};
  r->blocks = b;
 }
 b->used += size;
 return b->data + b->used - size;
}
static void keep(results *r, strview *text) { *text = text->size ? textcopyz(room(r, text->size + 1), *text) : (strview){}; }
results *resultsnew(loadkind type) {
 results *r = malloc(sizeof(*r) + 8 * sizeof(trackref) + sizeof(block) + 4096);
 block *b = (block *)((trackref *)(r + 1) + 8);
 *b = (block){.cap = 4096};
 *r = (results){.type = type, .selected = -1, .tracks = (trackref *)(r + 1), .cap = 8, .blocks = b};
 return r;
}
void setlist(results *r, const listinfo *list) {
 listinfo *c = &r->list;
 *c = *list;
 strview *texts[] = {&c->name, &c->identifier, &c->uri, &c->artworkurl, &c->author, &c->authorurl};
 for(size_t i = 0; i < _Countof(texts); ++i) keep(r, texts[i]);
}
void addtrack(results *r, const trackref *track) {
 if(r->count == r->cap) {
  if(r->cap == 8) r->tracks = memcpy(malloc(16 * sizeof(trackref)), r->tracks, 8 * sizeof(trackref)), r->cap = 16;
  else r->tracks = growarray(r->tracks, &r->cap, r->count + 1, 8, sizeof(*r->tracks));
 }
 trackref *t = &r->tracks[r->count++];
 *t = *track;
 strview *texts[] = {&t->title, &t->author, &t->identifier, &t->uri, &t->artworkurl, &t->isrc};
 for(size_t i = 0; i < _Countof(texts); ++i) keep(r, texts[i]);
 trackopt *options = room(r, track->trackcount * sizeof(*options));
 for(size_t i = 0; i < track->trackcount; ++i) {
  options[i] = track->audiotracks[i];
  keep(r, &options[i].id);
  keep(r, &options[i].name);
 }
 t->audiotracks = options;
}
bool hasid(const results *r, strview id) {
 size_t i = 0;
 while(i < r->count && !textequal(r->tracks[i].identifier, id)) ++i;
 return i < r->count;
}
void resultsfree(results *r) {
 if(!r) return;
 while(r->blocks->next) {
  block *b = r->blocks;
  r->blocks = b->next;
  free(b);
 }
 if(r->cap > 8) free(r->tracks);
 free(r);
}
