// SPDX-License-Identifier: Apache-2.0
#include "plr.h"
static void *pack(size_t head, strview **fields, size_t count) {
 size_t size = head;
 for(size_t i = 0; i < count; ++i) size += fields[i]->size + 1;
 char *data = malloc(size), *at = data + head;
 for(size_t i = 0; i < count; ++i) {
  *fields[i] = textcopyz(at, *fields[i]);
  at += fields[i]->size + 1;
 }
 return data;
}
static void retain(atomic_uint *refs) {
 if(refs) atomic_fetch_add_explicit(refs, 1, memory_order_relaxed);
}
static void release(atomic_uint *refs) {
 if(refs && atomic_fetch_sub_explicit(refs, 1, memory_order_acq_rel) == 1) free(refs);
}
void plrtext(strview *to, strview from) {
 const strview old = *to;
 *to = from.size ? textcopyz(malloc(from.size + 1), from) : (strview){};
 textfree(old);
}
plr *plrclone(const plr *p) {
 plr *copy = malloc(sizeof(*copy));
 *copy = *p;
 atomic_init(&copy->refs, 1);
 copy->userdata = copy->next = (strview){};
 retain((atomic_uint *)copy->track);
 retain((atomic_uint *)copy->voice);
 plrtext(&copy->userdata, p->userdata);
 plrtext(&copy->next, p->next);
 return copy;
}
void plrfree(plr *p) {
 if(!p || atomic_fetch_sub_explicit(&p->refs, 1, memory_order_acq_rel) > 1) return;
 release((atomic_uint *)p->track);
 release((atomic_uint *)p->voice);
 textfree(p->userdata);
 textfree(p->next);
 free(p);
}
void plrtrack(plr *p, const trackref *track, strview encoded, strview dub) {
 trackdata *data = nullptr;
 if(track) {
  trackdata copy = {.view = *track, .encoded = encoded, .dub = dub};
  trackref *t = &copy.view;
  data = pack(sizeof(*data), (strview *[]){&t->title, &t->author, &t->identifier, &t->sourcename, &t->uri, &t->artworkurl, &t->isrc, &copy.encoded, &copy.dub}, 9);
  *data = copy;
  atomic_init(&data->refs, 1);
 }
 release((atomic_uint *)p->track);
 p->track = data;
 p->position_ms = track ? track->position_ms : 0;
 p->end_ms = 0;
 p->playing = p->started = false;
 plrtext(&p->userdata, (strview){});
}
void plrvoice(plr *p, const voicestate *voice) {
 voicestate *data = nullptr;
 if(voice) {
  voicestate copy = *voice;
  data = pack(sizeof(*data), (strview *[]){&copy.token, &copy.session, &copy.endpoint, &copy.channel}, 4);
  *data = copy;
  atomic_init(&data->refs, 1);
 }
 release((atomic_uint *)p->voice);
 p->voice = data;
 p->status = (voicestatus){.ping_ms = -1};
 p->playing = false;
}
