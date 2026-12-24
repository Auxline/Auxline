// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "crypto.h"
#include <stdint.h>
typedef struct {
 const uint8_t *data;
 size_t len;
} bin;
typedef struct {
 uint8_t *buf;
 size_t len, cap;
} blob;
typedef struct {
 uint64_t user, channel;
 p256key sign, leaf, init;
 blob package, ext;
} mlskeys;
typedef struct {
 uint64_t epoch;
 uint32_t self;
 blob ctx, tree;
 p256key leaf;
 uint8_t path[8][32], init[32], member[32], confirmed[32], interim[32], media[32], tag[33];
} mlsgroup;
typedef struct mlsprop {
 struct mlsprop *next;
 uint8_t ref[32];
 uint32_t leaf;
 bin package;
} mlsprop;
void mlsexpand(uint8_t *out, size_t n, const uint8_t secret[32], const char *label, bin ctx);
void freshkeys(mlskeys *me);
void mlsdrop(mlskeys *me);
void mlssender(mlskeys *me, bin sender);
void mlspropose(mlsprop **queue, uint64_t epoch, bin in);
mlsgroup *mlsstart(const mlskeys *me);
mlsgroup *mlscommit(const mlskeys *me, const mlsgroup *now, mlsprop *queue, blob *out);
mlsgroup *mlsapply(const mlskeys *me, const mlsgroup *now, mlsprop *queue, bin in);
mlsgroup *mlsjoin(const mlskeys *me, bin in);
void mlsfree(mlsgroup *group);
