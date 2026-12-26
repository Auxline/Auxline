// SPDX-License-Identifier: Apache-2.0
#include "bytes.h"
#include "demux.h"
#include <stdlib.h>
#include <string.h>
mstatus iocheck(const mediain *input) { return gaveup(input->cancel) ? cancelled : mediaok; }
mstatus ioexact(mediain *input, uint8_t *buffer, size_t count) {
 while(count) {
  size_t n;
  const mstatus status= input->ops->read(input, buffer, count, &n);
  if(status != mediaok) return status == mediaeof ? badmedia : status;
  buffer+= n;
  count-= n;
 }
 return mediaok;
}
void inputfree(mediain *input) {
 if(input) input->ops->destroy(input);
}
struct mediademux {
 alignas(max_align_t) const demuxops *ops;
 mediainfo info;
};
static const demuxops *pick(const uint8_t *head) {
 const uint32_t magic= readbe32(head);
 if(magic == 0x1a45dfa3) return &webmops;
 if(!memcmp(head + 4, "ftyp", 4)) return &aacops;
 return magic >> 21 == 0x7ff || !memcmp(head, "ID3", 3) ? &mp3ops : nullptr;
}
mstatus demuxopen(mediain *io, int64_t wantms, mediademux **out) {
 demuxin source= {.io= io, .wantms= wantms};
 const demuxops *ops= io->ops->segments ? &aacops : nullptr;
 mstatus status= ops ? mediaok : io->ops->size(io, &source.size);
 if(status == mediaok && !ops) {
  uint8_t head[8];
  status= ioexact(io, head, sizeof(head));
  if(status == mediaok) ops= pick(head), status= ioseek(io, 0);
 }
 if(status != mediaok) return status;
 if(!ops) return nosource;
 mediademux *demuxer= calloc(1, sizeof(*demuxer) + ops->statesize);
 demuxer->ops= ops;
 status= ops->open(demuxer + 1, &source, &demuxer->info);
 if(status == mediaok) *out= demuxer;
 else demuxend(demuxer);
 return status;
}
void demuxend(mediademux *demuxer) {
 if(!demuxer) return;
 demuxer->ops->close(demuxer + 1);
 free(demuxer);
}
const mediainfo *demuxinfo(const mediademux *demuxer) { return &demuxer->info; }
mstatus demuxseek(mediademux *demuxer, uint64_t sample) { return demuxer->ops->seek(demuxer + 1, sample); }
mstatus demuxnext(mediademux *demuxer, pktview *packet) { return demuxer->ops->next(demuxer + 1, packet); }
