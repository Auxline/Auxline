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
  if(!b) return nullptr;
  *b = (block){.next = r->blocks, .cap = cap};
  r->blocks = b;
 }
 b->used += size;
 return b->data + b->used - size;
}
static bool keep(results *r, strview *text) {
 char *copy = text->size ? room(r, text->size + 1) : nullptr;
 if(text->size && !copy) return false;
 *text = copy ? textcopyz(copy, *text) : (strview){};
 return true;
}
results *resultsnew(loadkind type) {
 results *r = malloc(sizeof(*r));
 if(r) *r = (results){.type = type, .selected = -1};
 return r;
}
bool setlist(results *r, const listinfo *list) {
 listinfo *c = &r->list;
 *c = *list;
 return keep(r, &c->name) && keep(r, &c->identifier) && keep(r, &c->uri) && keep(r, &c->artworkurl) && keep(r, &c->author) && keep(r, &c->authorurl);
}
bool addtrack(results *r, const trackref *track) {
 if(r->count == r->cap) {
  trackref *tracks = growarray(r->tracks, &r->cap, r->count + 1, 8, sizeof(*tracks));
  if(!tracks) return false;
  r->tracks = tracks;
 }
 trackref *t = &r->tracks[r->count];
 *t = *track;
 if(!keep(r, &t->title) || !keep(r, &t->author) || !keep(r, &t->identifier) || !keep(r, &t->uri) || !keep(r, &t->artworkurl) || !keep(r, &t->isrc)) return false;
 trackopt *options = track->trackcount ? room(r, track->trackcount * sizeof(*options)) : nullptr;
 if(track->trackcount && !options) return false;
 for(size_t i = 0; i < track->trackcount; ++i) {
  options[i] = track->audiotracks[i];
  if(!keep(r, &options[i].id) || !keep(r, &options[i].name)) return false;
 }
 t->audiotracks = options;
 ++r->count;
 return true;
}
bool hasid(const results *r, strview id) {
 size_t i = 0;
 while(i < r->count && !textequal(r->tracks[i].identifier, id)) ++i;
 return i < r->count;
}
void resultsfree(results *r) {
 if(!r) return;
 while(r->blocks) {
  block *b = r->blocks;
  r->blocks = b->next;
  free(b);
 }
 free(r->tracks);
 free(r);
}
