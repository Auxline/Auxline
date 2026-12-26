// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
typedef struct davectx davectx;
struct vconn;
void davesend(struct vconn *v, uint8_t op, const uint8_t *data, size_t n);
void davereply(struct vconn *v, int op, int id);
[[nodiscard]] davectx *davenew(uint64_t user, uint64_t channel, struct vconn *v);
void davefree(davectx *c);
bool daveready(const davectx *c);
void davesess(davectx *c, uint16_t version);
void daveprep(davectx *c, int id, uint16_t version);
void daverun(davectx *c, int id);
void daveread(davectx *c, uint8_t op, const uint8_t *data, size_t n);
size_t daveseal(davectx *c, const uint8_t *opus, size_t n, uint8_t *out);
