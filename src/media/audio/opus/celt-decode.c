// SPDX-License-Identifier: Apache-2.0
#include "celt-core.h"
#include "celt-decode.h"
#include "conceal.h"
struct wb_state {
 struct no_celt high;
 struct conceal conceal;
};
void wb_reset(wb_state *s) {
 memset(s, 0, sizeof *s);
 for(int c = 0; c < 2; c++)
  for(int j = 0; j < m; j++) s->high.spectrum.e1[c][j] = s->high.spectrum.e2[c][j] = -28.f;
}
wb_state *wb_create(void) {
 wb_state *s = malloc(sizeof *s);
 if(s) wb_reset(s);
 return s;
}
[[gnu::noinline]] static bool celt_to_mono(struct no_celt *s, const uint8_t *packet, const struct no_packet *parsed, float *output, int n) {
 float scratch[2 * 5760];
 if(!celt_parsed(s, packet, parsed, scratch)) return false;
 for(int i = 0; i < n; i++) output[i] = .5f * (scratch[2 * i] + scratch[2 * i + 1]);
 return true;
}
int wb_decode48(wb_state *s, const uint8_t *packet, const struct no_packet *p, float *output, int cap, int channels) {
 const int n = p->frames * p->frame_samples;
 if(!s || !output || n <= 0 || n > 5760 || n > cap || channels < 1 || channels > 2 || p->config < 16) return -1;
 const bool dtx = p->length[0] <= 1;
 for(int j = 1; j < p->frames; j++)
  if((p->length[j] <= 1) != dtx) return -1;
 if(dtx) {
  conceal_pcm(&s->conceal, output, n, channels, true);
  return n;
 }
 const bool decoded = channels == 2 ? celt_parsed(&s->high, packet, p, output) : celt_to_mono(&s->high, packet, p, output, n);
 if(!decoded) return -1;
 conceal_join(&s->conceal, output, n, channels);
 conceal_record(&s->conceal, output, n, channels);
 return n;
}
#include "lm2-encode.h"
