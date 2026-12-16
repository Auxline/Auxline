// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
typedef struct wb_state wb_state;
wb_state *wb_create(void);
void wb_reset(wb_state *s);
struct no_packet;
int wb_decode48(wb_state *s, const uint8_t *packet, const struct no_packet *p, float *output, int cap, int channels);
int wb_loss48(wb_state *s, float *output, int samples, int channels, bool dtx);
