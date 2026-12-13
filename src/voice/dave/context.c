// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "grow.h"
#include "../gateway/gateway-limits.h"
#include "context.h"
#include "mls/key-package.h"
#include "sender.h"
#include <openssl/crypto.h>
#include <openssl/sha.h>
#include <stdlib.h>
#include <string.h>
enum { ready = 23, proposals = 27 };
struct snapshot {
 struct mls_epoch epoch;
 CBB context, tree;
 EVP_HPKE_KEY leaf;
 uint8_t media[16];
 uint8_t commit_hash[32];
};
struct dave_ctx {
 uint64_t user, channel, *known;
 size_t nknown, known_capacity, npending;
 void *opaque;
 dave_binary_sender binary;
 dave_json_sender json;
 struct join_keys keys;
 CBB package, extension;
 CBS own_leaf, ext_sender_wire;
 uint8_t ref[32], gateway_key[65];
 struct dave_proposals queue;
 struct snapshot *current, *pending[16];
 struct sender *audio, *next_audio;
 uint16_t version, pending_version;
 uint32_t ssrc;
 int transition;
 bool has_package, has_external, has_transition, failure, active_group, keep_audio;
};
static void clear_bytes(CBB *c) {
 CBB_cleanup(c);
 CBB_zero(c);
}
static struct snapshot *snapshot_new(void) {
 struct snapshot *s = calloc(1, sizeof(*s));
 if(!s) return nullptr;
 if(CBB_init(&s->context, 256) && CBB_init(&s->tree, 256)) return s;
 CBB_cleanup(&s->context);
 CBB_cleanup(&s->tree);
 free(s);
 return nullptr;
}
static void snapshot_free(struct snapshot *s) {
 if(!s) return;
 CBB_cleanup(&s->context);
 CBB_cleanup(&s->tree);
 EVP_HPKE_KEY_cleanup(&s->leaf);
 OPENSSL_cleanse(s, sizeof(*s));
 free(s);
}
static void clear_pending(dave_ctx *c) {
 for(size_t i = 0; i < c->npending; ++i) snapshot_free(c->pending[i]);
 c->npending = 0;
 proposals_free(&c->queue);
}
static void reset_group(dave_ctx *c) {
 clear_pending(c);
 snapshot_free(c->current);
 c->current = nullptr;
 if(c->audio) sender_free(c->audio);
 if(c->next_audio) sender_free(c->next_audio);
 c->audio = nullptr;
 c->next_audio = nullptr;
 join_keys_cleanup(&c->keys);
 c->keys = (typeof(c->keys)){};
 clear_bytes(&c->package);
 c->has_package = false;
 c->has_transition = false;
 c->active_group = false;
}
static bool uid_from(const char *id, size_t len, uint64_t *out) { return ascii_uint(id, len, 10, UINT64_MAX, out) && *out != 0; }
dave_ctx *dave_ctx_create(const char *id, size_t len, uint64_t channel, void *opaque, dave_binary_sender binary, dave_json_sender json) {
 uint64_t user;
 if(!uid_from(id, len, &user)) return nullptr;
 dave_ctx *c = calloc(1, sizeof(*c));
 if(c) *c = (dave_ctx){.user = user, .channel = channel, .opaque = opaque, .binary = binary, .json = json};
 return c;
}
void dave_ctx_free(dave_ctx *c) {
 if(!c) return;
 reset_group(c);
 clear_bytes(&c->extension);
 free(c->known);
 free(c);
}
uint16_t dave_max_version(const dave_ctx *c) { return c ? 1 : 0; }
bool dave_send_ready(const dave_ctx *c) { return !c->failure && (!c->version || c->audio); }
bool dave_awaiting_group(const dave_ctx *c) { return !c->failure && c->version && !c->audio; }
void dave_audio_ssrc(dave_ctx *c, uint32_t ssrc) { c->ssrc = ssrc; }
void dave_session(dave_ctx *c, uint16_t version) {
 reset_group(c);
 c->version = version;
 c->failure = version > 1;
 if(!version || c->failure) return;
 c->has_package = CBB_init(&c->package, 512) && key_package(&c->package, &c->keys, c->user);
 if(c->has_package) {
  CBS data;
  CBS_init(&data, CBB_data(&c->package), CBB_len(&c->package));
  c->has_package = mls_key_package(data, &c->own_leaf, c->ref) != 0;
 }
 if(!c->has_package) {
  c->failure = true;
  return;
 }
 c->binary(c->opaque, 26, CBB_data(&c->package), CBB_len(&c->package));
}
void dave_execute(dave_ctx *c, int id) {
 if(!c->has_transition || c->transition != id) return;
 c->has_transition = false;
 if(c->keep_audio) return;
 if(c->audio) sender_free(c->audio);
 c->audio = c->next_audio;
 c->next_audio = nullptr;
 c->version = c->pending_version;
 if(!c->version) reset_group(c);
 else if(!c->audio) dave_session(c, 1);
}
static bool prepare(dave_ctx *c, int id, uint16_t version, bool retain) {
 if(id < 0 || id > UINT16_MAX || version > 1 || c->failure) return false;
 if(c->has_transition && (c->transition != id || c->pending_version != version || c->keep_audio != retain)) return false;
 c->has_transition = true;
 c->transition = id;
 c->pending_version = version;
 c->keep_audio = retain;
 if(id) c->json(c->opaque, ready, id);
 else dave_execute(c, id);
 return true;
}
void prepare_epoch(dave_ctx *c, int id, uint32_t epoch, uint16_t version) {
 if(epoch == 1 && version == 1) {
  dave_session(c, version);
  return;
 }
 if(epoch < 2 || version != 1 || !c->audio || !prepare(c, id, version, true)) c->failure = true;
}
void dave_prepare(dave_ctx *c, int id, uint16_t version) {
 if(!prepare(c, id, version, c->audio && version == c->version)) c->failure = true;
}
void dave_user_joined(dave_ctx *c, const char *id, size_t len) {
 uint64_t user;
 if(!uid_from(id, len, &user) || user == c->user) return;
 for(size_t i = 0; i < c->nknown; ++i)
  if(c->known[i] == user) return;
 if(c->nknown == mls_leaves) {
  c->failure = true;
  return;
 }
 if(c->nknown == c->known_capacity) {
  uint64_t *next = grow_array(c->known, &c->known_capacity, c->nknown + 1U, 4, mls_leaves, sizeof(*next));
  if(!next) {
   c->failure = true;
   return;
  }
  c->known = next;
 }
 c->known[c->nknown++] = user;
}
void dave_user_left(dave_ctx *c, const char *id, size_t len) {
 uint64_t user;
 if(!uid_from(id, len, &user)) return;
 for(size_t i = 0; i < c->nknown; ++i)
  if(c->known[i] == user) {
   c->known[i] = c->known[--c->nknown];
   return;
  }
}
static int establish(dave_ctx *c) {
 if(c->current) return 1;
 if(!c->has_package || !c->has_external) return 0;
 c->current = snapshot_new();
 CBS extensions;
 CBS_init(&extensions, CBB_data(&c->extension), CBB_len(&c->extension));
 if(c->current && mls_local_group(c->own_leaf, extensions, c->channel, &c->current->epoch, &c->current->context, &c->current->tree)) return 1;
 snapshot_free(c->current);
 c->current = nullptr;
 return 0;
}
static int propose(dave_ctx *c, CBS data) {
 if(!establish(c) || !proposals_apply(&c->queue, data, c->gateway_key, c->channel, c->current->epoch.epoch, c->user, c->known, c->nknown) ||
    !proposals_known(&c->queue, c->user, c->known, c->nknown))
  return 0;
 if(!c->queue.count) return 1;
 CBB commit = {}, welcome = {};
 struct snapshot *s = snapshot_new();
 int ok = s && CBB_init(&commit, 512) && CBB_init(&welcome, 512) &&
          mls_make_commit(&c->current->epoch, &c->queue, &c->keys, c->user, &commit, &welcome, &s->leaf, &s->epoch, &s->context, &s->tree, s->media);
 if(ok) {
  SHA256(CBB_data(&commit), CBB_len(&commit), s->commit_hash);
  ok = (!CBB_len(&welcome) || CBB_add_bytes(&commit, CBB_data(&welcome), CBB_len(&welcome))) && CBB_len(&commit) <= gateway_msg_max - 1U;
 }
 if(ok) {
  if(c->npending == 16) {
   snapshot_free(c->pending[0]);
   --c->npending;
   memmove(c->pending, c->pending + 1, c->npending * sizeof(c->pending[0]));
  }
  c->pending[c->npending++] = s;
  c->binary(c->opaque, 28, CBB_data(&commit), CBB_len(&commit));
 } else snapshot_free(s);
 CBB_cleanup(&commit);
 CBB_cleanup(&welcome);
 return ok;
}
static struct snapshot *join(dave_ctx *c, CBS wire) {
 if(c->active_group || !c->has_external || !c->has_package) return nullptr;
 CBB secrets = {};
 struct snapshot *s = snapshot_new();
 const bool allocated = CBB_init(&secrets, 128) != 0;
 int ok = s && allocated && mls_welcome_open(wire, &c->keys, c->ref, &secrets, &s->context);
 if(ok) {
  CBS info, gs, ext;
  CBS_init(&info, CBB_data(&s->context), CBB_len(&s->context));
  CBS_init(&gs, CBB_data(&secrets), CBB_len(&secrets));
  CBS_init(&ext, CBB_data(&c->extension), CBB_len(&c->extension));
  ok = mls_admit_welcome(gs, info, &c->keys, c->channel, c->user, c->own_leaf, ext, c->known, c->nknown, s->media, &s->epoch);
  if(ok) s->epoch.extensions = ext;
 }
 if(allocated && CBB_len(&secrets)) OPENSSL_cleanse((void *)CBB_data(&secrets), CBB_len(&secrets));
 clear_bytes(&secrets);
 if(!ok) {
  snapshot_free(s);
  return nullptr;
 }
 return s;
}
static struct snapshot *accept_commit(dave_ctx *c, CBS wire) {
 if(!c->current || !proposals_known(&c->queue, c->user, c->known, c->nknown)) return nullptr;
 if(c->npending) {
  uint8_t hash[32];
  SHA256(CBS_data(&wire), CBS_len(&wire), hash);
  for(size_t i = 0; i < c->npending; ++i) {
   if(!CRYPTO_memcmp(hash, c->pending[i]->commit_hash, 32)) {
    if(!mls_queue_matches(wire, &c->current->epoch, &c->queue)) return nullptr;
    struct snapshot *s = c->pending[i];
    c->pending[i] = nullptr;
    return s;
   }
  }
 }
 if(!c->active_group) return nullptr;
 struct snapshot *s = snapshot_new();
 if(!s) return nullptr;
 if(!mls_dave_commit(wire, &c->current->epoch, &c->queue, &c->keys, c->user, s->media, &s->epoch, &s->context, &s->tree)) {
  snapshot_free(s);
  return nullptr;
 }
 return s;
}
void dave_on_binary(dave_ctx *c, uint8_t opcode, const uint8_t *data, size_t length) {
 if(c->failure) return;
 CBS wire;
 CBS_init(&wire, data, length);
 if(opcode == 25) {
  if(c->has_external) {
   if(!CBS_mem_equal(&c->ext_sender_wire, data, length)) c->failure = true;
   return;
  }
  c->has_external = CBB_init(&c->extension, 128) && mls_local_profile(wire, &c->extension, c->gateway_key, &c->ext_sender_wire);
  c->failure = !c->has_external;
  return;
 }
 if(opcode == proposals) {
  if(!propose(c, wire)) { c->failure = true; }
  return;
 }
 if(opcode != 30 && opcode != 29) return;
 uint16_t id;
 if(!CBS_get_u16(&wire, &id) || c->has_transition) return;
 struct snapshot *s = opcode == 30 ? join(c, wire) : accept_commit(c, wire);
 struct sender *audio = s ? sender_new(s->media) : nullptr;
 if(!s || !audio) {
  snapshot_free(s);
  c->json(c->opaque, 31, id);
  c->failure = true;
  return;
 }
 if(EVP_HPKE_KEY_kem(&s->leaf)) EVP_HPKE_KEY_move(&c->keys.leaf, &s->leaf);
 snapshot_free(c->current);
 c->current = s;
 clear_pending(c);
 c->active_group = true;
 c->next_audio = audio;
 if(!prepare(c, id, 1, false)) c->failure = true;
}
bool dave_encrypt_opus(dave_ctx *c, uint32_t ssrc, const uint8_t *opus, size_t n, uint8_t *out, size_t *len) {
 if(ssrc != c->ssrc) return false;
 if(!c->version) {
  memcpy(out, opus, n);
  *len = n;
  return true;
 }
 *len = sender_seal(c->audio, opus, n, out);
 return *len != 0;
}
