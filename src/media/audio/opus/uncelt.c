// SPDX-License-Identifier: Apache-2.0
#include "celtcore.h"
#include "uncelt.h"
void wbreset(struct nocelt *s) {
 memset(s, 0, sizeof *s);
 for(int c = 0; c < 2; c++)
  for(int j = 0; j < m; j++) s->spectrum.e1[c][j] = s->spectrum.e2[c][j] = -28.f;
}
struct nocelt *wbcreate(void) {
 struct nocelt *s = malloc(sizeof *s);
 wbreset(s);
 return s;
}
[[gnu::noinline]] static void tomono(struct nocelt *s, const uint8_t *packet, const struct nopacket *parsed, float *output, int n) {
 float scratch[2 * 5760];
 celtparsed(s, packet, parsed, scratch);
 for(int i = 0; i < n; i++) output[i] = .5f * (scratch[2 * i] + scratch[2 * i + 1]);
}
void wbdecode48(struct nocelt *s, const uint8_t *packet, const struct nopacket *p, float *output, int channels) {
 const int n = p->frames * p->samples;
 if(p->length[0] <= 1) {
  memset(output, 0, (size_t)(n * channels) * sizeof *output);
  return;
 }
 if(channels == 2) celtparsed(s, packet, p, output);
 else tomono(s, packet, p, output, n);
}
#include "lm2enc.h"
