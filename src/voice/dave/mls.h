// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <openssl/bytestring.h>
#include <openssl/ec_key.h>
#include <openssl/hpke.h>
#include <stdint.h>
typedef struct {
 uint64_t user, channel;
 EC_KEY *sign;
 EVP_HPKE_KEY leaf, init;
 CBB package, ext;
} mlskeys;
typedef struct {
 uint64_t epoch;
 uint32_t self;
 CBB ctx, tree;
 EVP_HPKE_KEY leaf;
 uint8_t path[8][32], init[32], member[32], confirmed[32], interim[32], media[32], tag[33];
} mlsgroup;
typedef struct mlsprop {
 struct mlsprop *next;
 uint8_t ref[32];
 uint32_t leaf;
 CBS package;
} mlsprop;
void mlsexpand(uint8_t *out, size_t n, const uint8_t secret[32], const char *label, CBS ctx);
void freshkeys(mlskeys *me);
void mlsdrop(mlskeys *me);
void mlssender(mlskeys *me, CBS sender);
void mlspropose(mlsprop **queue, uint64_t epoch, CBS in);
mlsgroup *mlsstart(const mlskeys *me);
mlsgroup *mlscommit(const mlskeys *me, const mlsgroup *now, mlsprop *queue, CBB *out);
mlsgroup *mlsapply(const mlskeys *me, const mlsgroup *now, mlsprop *queue, CBS in);
mlsgroup *mlsjoin(const mlskeys *me, CBS in);
void mlsfree(mlsgroup *group);
