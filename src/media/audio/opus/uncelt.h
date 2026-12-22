// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
struct nocelt;
struct nocelt *wbcreate(void);
void wbreset(struct nocelt *s);
struct nopacket;
int wbdecode48(struct nocelt *s, const uint8_t *packet, const struct nopacket *p, float *output, int channels);
