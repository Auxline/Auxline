// SPDX-License-Identifier: Apache-2.0
#include "bytes.h"
#include "demux.h"
#include <stdlib.h>
#include <string.h>
struct mediademux {
 alignas(max_align_t) const demuxops *ops;
 mediainfo info;
};
static const demuxops *pick(const uint8_t *head) {
 const uint32_t magic = readbe32(head);
 if(magic == 0x1a45dfa3) return &webmops;
 if(!memcmp(head + 4, "ftyp", 4) || (magic & 0xfff60000) == 0xfff00000) return &aacops;
 return magic >> 21 == 0x7ff || !memcmp(head, "ID3", 3) ? &mp3ops : nullptr;
}
mediastatus demuxopen(mediain *io, int64_t want_ms, mediademux **out) {
 demuxin source = {.io = io, .want_ms = want_ms};
 const demuxops *ops = io->ops->segments ? &aacops : nullptr;
 mediastatus status = io->ops->size ? io->ops->size(io, &source.size) : mediaok;
 if(status == mediaok && !ops) {
  uint8_t head[8];
  status = ioexact(io, head, sizeof(head));
  if(status == mediaok) ops = pick(head);
  if(status == mediaok) status = ioseek(io, 0);
 }
 if(status != mediaok) return status;
 if(!ops || (!source.size && !io->ops->segments && ops != &mp3ops)) return nosource;
 mediademux *demuxer = calloc(1, sizeof(*demuxer) + ops->statesize);
 if(!demuxer) return nomemory;
 demuxer->ops = ops;
 status = ops->open(demuxer + 1, &source, &demuxer->info);
 if(status == mediaok) *out = demuxer;
 else demuxclose(demuxer);
 return status;
}
void demuxclose(mediademux *demuxer) {
 if(!demuxer) return;
 demuxer->ops->close(demuxer + 1);
 free(demuxer);
}
const mediainfo *demuxinfo(const mediademux *demuxer) { return &demuxer->info; }
mediastatus demuxseek(mediademux *demuxer, uint64_t sample) { return demuxer->ops->seek(demuxer + 1, sample); }
mediastatus demuxnext(mediademux *demuxer, packetview *packet) { return demuxer->ops->next(demuxer + 1, packet); }
