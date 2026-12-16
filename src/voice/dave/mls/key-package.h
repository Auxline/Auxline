// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <openssl/bytestring.h>
#include <openssl/evp.h>
#include <openssl/hpke.h>
#include <stdint.h>
enum { mls_leaves = 128, mls_nodes = 2 * mls_leaves - 1, mls_levels = 7 };
static inline CBS cbb_view(const CBB *buffer) {
 CBS out;
 CBS_init(&out, CBB_data(buffer), CBB_len(buffer));
 return out;
}
struct mls_set { uint64_t word[mls_leaves / 64]; };
static inline int mls_has(const struct mls_set *s, size_t i) { return (int)((s->word[i / 64] >> (i % 64)) & 1); }
static inline void mls_mark(struct mls_set *s, size_t i) { s->word[i / 64] |= UINT64_C(1) << (i % 64); }
struct join_keys {
 EVP_PKEY *signer;
 EVP_HPKE_KEY leaf;
 EVP_HPKE_KEY init;
};
int key_package(CBB *out, struct join_keys *keys, uint64_t user);
void join_keys_cleanup(struct join_keys *keys);
int mls_welcome_open(CBS welcome, const struct join_keys *keys, const uint8_t reference[32], CBB *group_secrets, CBB *group_info);
struct path_key_set {
 struct {
  size_t node;
  uint8_t secret[32];
 } entries[mls_levels];
 size_t count;
};
struct mls_epoch {
 struct path_key_set path;
 uint8_t init[32], membership[32], interim[32], confirmed[32];
 CBS context, extensions, tree;
 uint64_t group, epoch;
};
int labeled_signature(CBB *out, EVP_PKEY *key, const char *label, const uint8_t *bytes, size_t n);
int mls_admit_welcome(CBS secrets, CBS info, const struct join_keys *keys, uint64_t group, uint64_t user, CBS own_leaf, CBS expected_extensions, const uint64_t *recognized,
                      size_t count, uint8_t media[16], struct mls_epoch *state);
struct dave_proposal {
 uint8_t reference[32];
 uint16_t kind;
 uint64_t target;
 uint8_t *package;
 size_t package_len, leaf_offset, leaf_len;
};
struct dave_proposals {
 struct dave_proposal *items;
 size_t count;
};
int proposals_known(const struct dave_proposals *queue, uint64_t self, const uint64_t *recognized, size_t known_count);
void proposals_free(struct dave_proposals *queue);
int proposals_apply(struct dave_proposals *queue, CBS batch, const uint8_t sender_key[65], uint64_t group, uint64_t epoch, uint64_t self, const uint64_t *recognized,
                    size_t known_count);
int mls_dave_commit(CBS wire, const struct mls_epoch *previous, const struct dave_proposals *queue, const struct join_keys *keys, uint64_t user, uint8_t media[16],
                    struct mls_epoch *next, CBB *next_ctx, CBB *next_tree);
int mls_make_commit(const struct mls_epoch *previous, const struct dave_proposals *queue, const struct join_keys *keys, uint64_t user, CBB *commit, CBB *welcome,
                    EVP_HPKE_KEY *next_leaf, struct mls_epoch *next, CBB *next_ctx, CBB *next_tree, uint8_t media[16]);
int mls_local_profile(CBS sender, CBB *extensions, uint8_t public_key[65], CBS *stored_sender);
int mls_key_package(CBS package, CBS *leaf, uint8_t reference[32]);
int mls_local_group(CBS leaf, CBS extensions, uint64_t group, struct mls_epoch *state, CBB *out_context, CBB *out_tree);
int mls_queue_matches(CBS wire, const struct mls_epoch *state, const struct dave_proposals *proposals);
