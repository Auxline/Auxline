#include "key-package.h"
#include <stddefer.h>
#include <openssl/aead.h>
#include <openssl/crypto.h>
#include <openssl/digest.h>
#include <openssl/ec_key.h>
#include <openssl/hkdf.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/sha.h>
#include <string.h>
static int mls_v(CBS *c, CBS *v) {
 uint8_t start, x;
 if(!CBS_get_u8(c, &start)) return 0;
 const unsigned prefix = start >> 6;
 if(prefix == 3) return 0;
 uint32_t n = start & 63;
 for(unsigned i = 1; i < (1U << prefix); ++i) {
  if(!CBS_get_u8(c, &x)) return 0;
  n = (n << 8) | x;
 }
 if((prefix == 1 && n < 64) || (prefix == 2 && n < 16384)) return 0;
 return CBS_get_bytes(c, v, n);
}
static int append_v(CBB *out, CBS data) {
 const size_t n = CBS_len(&data);
 if(n >= (1UL << 30)) return 0;
 const int ok = n < 64 ? CBB_add_u8(out, (uint8_t)n) : n < 16384 ? CBB_add_u16(out, (uint16_t)(n | 0x4000)) : CBB_add_u32(out, (uint32_t)(n | 0x80000000));
 return ok && (!n || CBB_add_bytes(out, CBS_data(&data), n));
}
static int expand(uint8_t *out, size_t n, const uint8_t secret[32], const char *name) {
 uint8_t info[48] = {0, (uint8_t)n};
 const size_t len = strlen(name);
 info[2] = (uint8_t)(8 + len);
 memcpy(info + 3, "MLS 1.0 ", 8);
 memcpy(info + 11, name, len);
 info[11 + len] = 0;
 return HKDF_expand(out, n, EVP_sha256(), secret, 32, info, 12 + len);
}
int mls_welcome_open(CBS welcome, const struct join_keys *keys, const uint8_t reference[32], CBB *group_secrets, CBB *group_info) {
 uint16_t suite;
 CBS entries, encrypted, enc = {}, ciphertext = {};
 if(!CBS_get_u16(&welcome, &suite) || suite != 2 || !mls_v(&welcome, &entries) || !mls_v(&welcome, &encrypted) || CBS_len(&welcome)) return 0;
 while(CBS_len(&entries)) {
  CBS ref, kem, ct;
  if(!mls_v(&entries, &ref) || CBS_len(&ref) != 32 || !mls_v(&entries, &kem) || !mls_v(&entries, &ct)) return 0;
  if(CRYPTO_memcmp(CBS_data(&ref), reference, 32)) continue;
  if(CBS_len(&enc)) return 0;
  enc = kem;
  ciphertext = ct;
 }
 if(CBS_len(&enc) != 65 || CBS_len(&ciphertext) > 2048 || CBS_len(&encrypted) > 65536) return 0;
 CBB info;
 if(!CBB_init(&info, 128)) return 0;
 CBS label;
 CBS_init(&label, (const uint8_t *)"MLS 1.0 Welcome", 15);
 uint8_t secrets[2048];
 size_t secrets_len = 0;
 EVP_HPKE_CTX ctx;
 EVP_HPKE_CTX_zero(&ctx);
 int ok = append_v(&info, label) && append_v(&info, encrypted) &&
          EVP_HPKE_CTX_setup_recipient(&ctx, &keys->init, EVP_hpke_hkdf_sha256(), EVP_hpke_aes_128_gcm(), CBS_data(&enc), CBS_len(&enc), CBB_data(&info), CBB_len(&info)) &&
          EVP_HPKE_CTX_open(&ctx, secrets, &secrets_len, sizeof(secrets), CBS_data(&ciphertext), CBS_len(&ciphertext), nullptr, 0);
 EVP_HPKE_CTX_cleanup(&ctx);
 CBB_cleanup(&info);
 defer OPENSSL_cleanse(secrets, sizeof(secrets));
 if(!ok) return ok;
 CBS sec, joiner, path, psks;
 uint8_t has_path;
 CBS_init(&sec, secrets, secrets_len);
 ok = mls_v(&sec, &joiner) && CBS_len(&joiner) == 32 && CBS_get_u8(&sec, &has_path) && has_path <= 1 && (!has_path || (mls_v(&sec, &path) && CBS_len(&path) == 32)) &&
      mls_v(&sec, &psks) && !CBS_len(&psks) && !CBS_len(&sec);
 if(!ok) return ok;
 uint8_t extract[32], welcome_secret[32], key[16], nonce[12], zeros[32] = {};
 size_t extract_n, plain_n;
 uint8_t *plain = OPENSSL_malloc(CBS_len(&encrypted));
 EVP_AEAD_CTX aead;
 EVP_AEAD_CTX_zero(&aead);
 ok = plain && HKDF_extract(extract, &extract_n, EVP_sha256(), zeros, sizeof(zeros), CBS_data(&joiner), CBS_len(&joiner)) && extract_n == 32 &&
      expand(welcome_secret, sizeof(welcome_secret), extract, "welcome") && expand(key, sizeof(key), welcome_secret, "key") &&
      expand(nonce, sizeof(nonce), welcome_secret, "nonce") && EVP_AEAD_CTX_init(&aead, EVP_aead_aes_128_gcm(), key, sizeof(key), 16, nullptr) &&
      EVP_AEAD_CTX_open(&aead, plain, &plain_n, CBS_len(&encrypted), nonce, sizeof(nonce), CBS_data(&encrypted), CBS_len(&encrypted), nullptr, 0) &&
      CBB_add_bytes(group_secrets, secrets, secrets_len) && CBB_add_bytes(group_info, plain, plain_n);
 EVP_AEAD_CTX_cleanup(&aead);
 OPENSSL_cleanse(extract, sizeof(extract));
 OPENSSL_cleanse(welcome_secret, sizeof(welcome_secret));
 OPENSSL_cleanse(key, sizeof(key));
 OPENSSL_cleanse(nonce, sizeof(nonce));
 OPENSSL_clear_free(plain, CBS_len(&encrypted));
 return ok;
}
static int expand_ctx(uint8_t *out, size_t n, const uint8_t secret[32], const char *name, CBS context) {
 CBB info;
 CBS label;
 char name_buf[48];
 size_t len = strlen(name);
 if(len > sizeof(name_buf) - 8 || !CBB_init(&info, 128)) return 0;
 memcpy(name_buf, "MLS 1.0 ", 8);
 memcpy(name_buf + 8, name, len);
 CBS_init(&label, (const uint8_t *)name_buf, len + 8);
 const int ok =
 CBB_add_u16(&info, (uint16_t)n) && append_v(&info, label) && append_v(&info, context) && HKDF_expand(out, n, EVP_sha256(), secret, 32, CBB_data(&info), CBB_len(&info));
 CBB_cleanup(&info);
 return ok;
}
static int verify_signature(const uint8_t signer[65], CBS tbs, CBS signature, const char *full_label) {
 EC_KEY *ec = EC_KEY_new_by_curve_name(NID_X9_62_prime256v1);
 EVP_PKEY *key = EVP_PKEY_new();
 EVP_MD_CTX *md = EVP_MD_CTX_new();
 CBB msg;
 const int allocated = CBB_init(&msg, CBS_len(&tbs) + 40);
 CBS label;
 CBS_init(&label, (const uint8_t *)full_label, strlen(full_label));
 const int ok = allocated && ec && key && md && EC_KEY_oct2key(ec, signer, 65, 0) && EVP_PKEY_set1_EC_KEY(key, ec) && append_v(&msg, label) && append_v(&msg, tbs) &&
                EVP_DigestVerifyInit(md, nullptr, EVP_sha256(), nullptr, key) && EVP_DigestVerify(md, CBS_data(&signature), CBS_len(&signature), CBB_data(&msg), CBB_len(&msg));
 if(allocated) CBB_cleanup(&msg);
 EVP_MD_CTX_free(md);
 EVP_PKEY_free(key);
 EC_KEY_free(ec);
 return ok;
}
struct mls_tree_node {
 CBS raw;
 CBS signing_key;
 uint64_t id;
};
static int parse_tree_leaf(CBS *wire, struct mls_tree_node *node, CBS *sig_start, CBS *sig, uint8_t *source_kind) {
 uint8_t source;
 uint16_t cred;
 uint64_t not_before, not_after;
 CBS hpke, id, field;
 if(!mls_v(wire, &hpke) || CBS_len(&hpke) != 65 || !mls_v(wire, &node->signing_key) || CBS_len(&node->signing_key) != 65 || !CBS_get_u16(wire, &cred) || cred != 1 ||
    !mls_v(wire, &id) || CBS_len(&id) != 8 || !CBS_get_u64(&id, &node->id))
  return 0;
 for(unsigned i = 0; i < 5; ++i)
  if(!mls_v(wire, &field) || CBS_len(&field) % 2) return 0;
 if(!CBS_get_u8(wire, &source) || source < 1 || source > 3) return 0;
 if(source == 1 && (!CBS_get_u64(wire, &not_before) || !CBS_get_u64(wire, &not_after) || not_after < not_before)) return 0;
 if(source == 3 && (!mls_v(wire, &field) || (CBS_len(&field) && CBS_len(&field) != 32))) return 0;
 if(!mls_v(wire, &field)) return 0;
 if(sig_start) *sig_start = *wire;
 if(source_kind) *source_kind = source;
 if(!mls_v(wire, &field) || CBS_len(&field) < 8 || CBS_len(&field) > 72) return 0;
 if(sig) *sig = field;
 return 1;
}
static int parse_tree_parent(CBS *wire) {
 CBS hpke, hash, unmerged;
 return mls_v(wire, &hpke) && CBS_len(&hpke) == 65 && mls_v(wire, &hash) && (!CBS_len(&hash) || CBS_len(&hash) == 32) && mls_v(wire, &unmerged) && CBS_len(&unmerged) % 4 == 0;
}
static int mls_tree_hash(const struct mls_tree_node *nodes, size_t index, size_t level, uint8_t out[32]) {
 CBB msg;
 if(!CBB_init(&msg, 128)) return 0;
 const size_t n = CBS_len(&nodes[index].raw);
 int ok;
 if(!level) {
  ok = CBB_add_u8(&msg, 1) && CBB_add_u32(&msg, (uint32_t)(index / 2)) && CBB_add_u8(&msg, n != 0) && (!n || CBB_add_bytes(&msg, CBS_data(&nodes[index].raw), n));
 } else {
  uint8_t left[32], right[32];
  ok = mls_tree_hash(nodes, index - level, level / 2, left) && mls_tree_hash(nodes, index + level, level / 2, right) && CBB_add_u8(&msg, 2) && CBB_add_u8(&msg, n != 0) &&
       (!n || CBB_add_bytes(&msg, CBS_data(&nodes[index].raw), n)) && CBB_add_u8(&msg, 32) && CBB_add_bytes(&msg, left, 32) && CBB_add_u8(&msg, 32) &&
       CBB_add_bytes(&msg, right, 32);
 }
 if(ok) SHA256(CBB_data(&msg), CBB_len(&msg), out);
 CBB_cleanup(&msg);
 return ok;
}
static int tree_bytes(CBS extensions, CBS *out) {
 CBS tree = {}, v;
 while(CBS_len(&extensions)) {
  uint16_t type;
  if(!CBS_get_u16(&extensions, &type) || !mls_v(&extensions, &v)) return 0;
  if(type == 2) {
   if(CBS_len(&tree)) return 0;
   tree = v;
  }
 }
 return mls_v(&tree, out) && !CBS_len(&tree);
}
static int parse_tree(CBS wire, struct mls_tree_node nodes[mls_nodes], size_t *count) {
 *count = 0;
 while(CBS_len(&wire)) {
  uint8_t present, type;
  if(*count == mls_nodes || !CBS_get_u8(&wire, &present) || present > 1) return 0;
  const size_t i = (*count)++;
  if(!present) continue;
  const int leaf = (i & 1) == 0;
  if(!CBS_get_u8(&wire, &type) || type != (leaf ? 1 : 2)) return 0;
  const uint8_t *start = CBS_data(&wire);
  if(leaf ? !parse_tree_leaf(&wire, &nodes[i], nullptr, nullptr, nullptr) : !parse_tree_parent(&wire)) return 0;
  CBS_init(&nodes[i].raw, start, (size_t)(CBS_data(&wire) - start));
 }
 return *count && (*count & 1) && CBS_len(&nodes[*count - 1].raw);
}
static int write_tree(CBB *out, const struct mls_tree_node *nodes, size_t count) {
 while(count && !CBS_len(&nodes[count - 1].raw)) --count;
 for(size_t i = 0; i < count; ++i) {
  const size_t n = CBS_len(&nodes[i].raw);
  if(!CBB_add_u8(out, n != 0) || (n && (!CBB_add_u8(out, (i & 1) ? 2 : 1) || !CBB_add_bytes(out, CBS_data(&nodes[i].raw), n)))) return 0;
 }
 return count > 0;
}
static int tree_add_hash(CBS tree, CBS new_leaf, uint8_t out[32], CBB *tree_out) {
 struct mls_tree_node nodes[mls_nodes] = {}, newcomer = {};
 size_t count;
 CBS leaf = new_leaf, hpke_new;
 if(!parse_tree(tree, nodes, &count) || !parse_tree_leaf(&leaf, &newcomer, nullptr, nullptr, nullptr) || CBS_len(&leaf)) return 0;
 leaf = new_leaf;
 if(!mls_v(&leaf, &hpke_new)) return 0;
 for(size_t i = 0; i < count; ++i) {
  if(!CBS_len(&nodes[i].raw)) continue;
  CBS copy = nodes[i].raw, hpke;
  if(!mls_v(&copy, &hpke) || !CRYPTO_memcmp(CBS_data(&hpke), CBS_data(&hpke_new), 65)) return 0;
  if(!(i & 1) && (nodes[i].id == newcomer.id || !CRYPTO_memcmp(CBS_data(&nodes[i].signing_key), CBS_data(&newcomer.signing_key), 65))) return 0;
 }
 size_t slot = 0;
 while(slot < count && CBS_len(&nodes[slot].raw)) slot += 2;
 if(slot >= mls_nodes) return 0;
 nodes[slot].raw = new_leaf;
 if(slot >= count) count = slot + 1;
 CBB parent_buf[7];
 unsigned used = 0;
 int ok = 1;
 for(size_t i = 1; i < count && ok; i += 2) {
  const size_t span = (i + 1) & (0 - (i + 1));
  if(!CBS_len(&nodes[i].raw) || slot < i - (span - 1) || slot > i + span - 1) continue;
  CBS parent = nodes[i].raw, hpke, phash, unmerged;
  uint8_t updated[256];
  CBB list;
  CBB_init_fixed(&list, updated, sizeof(updated));
  int inserted = 0;
  ok = mls_v(&parent, &hpke) && mls_v(&parent, &phash) && mls_v(&parent, &unmerged) && !CBS_len(&parent);
  while(ok && CBS_len(&unmerged)) {
   uint32_t index;
   ok = CBS_get_u32(&unmerged, &index) && index != (uint32_t)(slot / 2);
   if(ok && !inserted && index > slot / 2) {
    ok = CBB_add_u32(&list, (uint32_t)(slot / 2));
    inserted = 1;
   }
   ok = ok && CBB_add_u32(&list, index);
  }
  if(ok && !inserted) ok = CBB_add_u32(&list, (uint32_t)(slot / 2));
  if(!ok || used >= 7 || !CBB_init(&parent_buf[used], 128)) {
   ok = 0;
   break;
  }
  CBB *encoded = &parent_buf[used++];
  CBS newlist;
  CBS_init(&newlist, CBB_data(&list), CBB_len(&list));
  ok = append_v(encoded, hpke) && append_v(encoded, phash) && append_v(encoded, newlist);
  CBS_init(&nodes[i].raw, CBB_data(encoded), CBB_len(encoded));
  CBB_cleanup(&list);
 }
 size_t width = 1;
 while(width < count + 1) width *= 2;
 if(ok) ok = mls_tree_hash(nodes, width / 2 - 1, width / 4, out);
 if(ok && tree_out) ok = write_tree(tree_out, nodes, count);
 while(used) CBB_cleanup(&parent_buf[--used]);
 return ok;
}
static int verify_welcome_tree(CBS expected_hash, const struct mls_tree_node *nodes, size_t count, size_t self, const struct join_keys *keys) {
 uint8_t local[65], root[32];
 size_t local_n = 0;
 CBS own = nodes[self].raw, hpke;
 if(!EVP_HPKE_KEY_public_key(&keys->leaf, local, &local_n, sizeof(local)) || local_n != 65 || !mls_v(&own, &hpke) || !CBS_mem_equal(&hpke, local, sizeof(local))) return 0;
 size_t n = 1;
 while(n < count + 1) n *= 2;
 return mls_tree_hash(nodes, n / 2 - 1, n / 4, root) && !CRYPTO_memcmp(root, CBS_data(&expected_hash), 32);
}
struct path_step {
 size_t parent, sibling, nresolution;
 uint16_t resolution[mls_leaves];
 CBS pub, encrypted;
 uint8_t parent_wire[101], parent_hash[32];
};
static size_t node_span(size_t i) { return (i + 1) & (0 - (i + 1)); }
static size_t parent_index(size_t i) {
 size_t span = node_span(i);
 return (i & (span << 1)) ? i - span : i + span;
}
static int below(size_t child, size_t node) {
 const size_t span = node_span(node);
 return child >= node - span + 1 && child <= node + span - 1;
}
static int tree_resolution(const struct mls_tree_node *nodes, size_t index, struct path_step *step) {
 CBS body = nodes[index].raw;
 const size_t span = node_span(index);
 if(!CBS_len(&body)) {
  if(span == 1) return 1;
  return tree_resolution(nodes, index - span / 2, step) && tree_resolution(nodes, index + span / 2, step);
 }
 if(step->nresolution == mls_leaves) return 0;
 step->resolution[step->nresolution++] = (uint16_t)index;
 if(span == 1) return 1;
 CBS field, leaves;
 if(!mls_v(&body, &field) || !mls_v(&body, &field) || !mls_v(&body, &leaves) || CBS_len(&body)) return 0;
 while(CBS_len(&leaves)) {
  uint32_t leaf;
  if(!CBS_get_u32(&leaves, &leaf) || leaf >= mls_leaves || step->nresolution == mls_leaves || !below(2u * leaf, index) || !CBS_len(&nodes[2u * leaf].raw)) return 0;
  step->resolution[step->nresolution++] = (uint16_t)(2u * leaf);
 }
 return 1;
}
static void clear_path(struct mls_tree_node *nodes, size_t leaf, size_t root) {
 for(size_t i = leaf; i != root;) {
  i = parent_index(i);
  nodes[i] = (struct mls_tree_node){};
 }
}
static int path_leaf_binding(CBS wire, CBS *hash) {
 CBS field;
 uint16_t cred;
 uint8_t source;
 int ok = mls_v(&wire, &field) && mls_v(&wire, &field) && CBS_get_u16(&wire, &cred) && cred == 1 && mls_v(&wire, &field);
 for(unsigned i = 0; i < 5 && ok; i++) ok = mls_v(&wire, &field);
 return ok && CBS_get_u8(&wire, &source) && source == 3 && mls_v(&wire, hash);
}
static int node_key_from(const uint8_t secret[32], EVP_HPKE_KEY *key, uint8_t pub[65]) {
 uint8_t node[32];
 size_t n;
 int ok = expand(node, 32, secret, "node") && EVP_HPKE_KEY_derive(key, EVP_hpke_p256_hkdf_sha256(), node, 32) && EVP_HPKE_KEY_public_key(key, pub, &n, 65) && n == 65;
 OPENSSL_cleanse(node, sizeof(node));
 return ok;
}
static int match_node_key(const uint8_t secret[32], CBS public_key, EVP_HPKE_KEY *key) {
 uint8_t pub[65];
 return CBS_len(&public_key) == sizeof(pub) && node_key_from(secret, key, pub) && !CRYPTO_memcmp(pub, CBS_data(&public_key), sizeof(pub));
}
static int parent_key_match(const uint8_t secret[32], CBS public_key) {
 EVP_HPKE_KEY key;
 EVP_HPKE_KEY_zero(&key);
 const int ok = match_node_key(secret, public_key, &key);
 EVP_HPKE_KEY_cleanup(&key);
 return ok;
}
static int decrypt_update(const EVP_HPKE_KEY *key, CBS address, CBS encrypted, CBS ctx, uint8_t secret[32]) {
 uint8_t plain[48];
 size_t n;
 CBS label;
 CBS_init(&label, (const uint8_t *)"MLS 1.0 UpdatePathNode", sizeof("MLS 1.0 UpdatePathNode") - 1);
 CBB info;
 EVP_HPKE_CTX hpke;
 EVP_HPKE_CTX_zero(&hpke);
 if(!CBB_init(&info, 256)) return 0;
 const int ok = append_v(&info, label) && append_v(&info, ctx) &&
                EVP_HPKE_CTX_setup_recipient(&hpke, key, EVP_hpke_hkdf_sha256(), EVP_hpke_aes_128_gcm(), CBS_data(&address), CBS_len(&address), CBB_data(&info), CBB_len(&info)) &&
                EVP_HPKE_CTX_open(&hpke, plain, &n, sizeof(plain), CBS_data(&encrypted), CBS_len(&encrypted), nullptr, 0) && n == 32;
 if(ok) memcpy(secret, plain, 32);
 OPENSSL_cleanse(plain, sizeof(plain));
 EVP_HPKE_CTX_cleanup(&hpke);
 CBB_cleanup(&info);
 return ok;
}
static int rebuild_parent(struct mls_tree_node *nodes, struct path_step *step, CBS parent_hash, uint8_t out[32]) {
 CBB parent_wire, tag;
 CBB_init_fixed(&parent_wire, step->parent_wire, sizeof(step->parent_wire));
 if(!append_v(&parent_wire, step->pub) || !append_v(&parent_wire, parent_hash) || !CBB_add_u8(&parent_wire, 0)) return 0;
 CBS_init(&nodes[step->parent].raw, CBB_data(&parent_wire), CBB_len(&parent_wire));
 uint8_t sibling[32], tmp[140];
 CBB_init_fixed(&tag, tmp, sizeof(tmp));
 int ok = mls_tree_hash(nodes, step->sibling, node_span(step->sibling) / 2, sibling) && append_v(&tag, step->pub) && append_v(&tag, parent_hash) && CBB_add_u8(&tag, 32) &&
          CBB_add_bytes(&tag, sibling, 32);
 if(ok) SHA256(CBB_data(&tag), CBB_len(&tag), out);
 CBB_cleanup(&tag);
 CBB_cleanup(&parent_wire);
 return ok;
}
static int apply_update_path(const struct mls_epoch *prior, const struct join_keys *keys, const uint8_t signer[65], uint32_t sender_leaf, CBS prepared_tree,
                             const struct mls_set *joiner_mask, CBS path, uint8_t next_hash[32], uint8_t commit_secret[32], struct path_key_set *new_path, CBB *next_tree) {
 struct mls_tree_node nodes[mls_nodes] = {}, fresh = {};
 struct path_step steps[mls_levels] = {};
 size_t count, own = mls_nodes;
 if(!parse_tree(prepared_tree, nodes, &count)) return 0;
 const size_t sender = (size_t)sender_leaf * 2;
 if(sender >= count || !CBS_len(&nodes[sender].raw) || CRYPTO_memcmp(CBS_data(&nodes[sender].signing_key), signer, 65)) return 0;
 uint8_t own_pub[65];
 size_t own_n;
 if(!EVP_HPKE_KEY_public_key(&keys->leaf, own_pub, &own_n, sizeof(own_pub)) || own_n != 65) return 0;
 for(size_t i = 0; i < count; i += 2) {
  CBS raw = nodes[i].raw, pub;
  if(CBS_len(&raw) && mls_v(&raw, &pub) && !CRYPTO_memcmp(CBS_data(&pub), own_pub, 65)) own = i;
 }
 if(own == mls_nodes || own == sender || mls_has(joiner_mask, own / 2)) return 0;
 size_t width = 1;
 while(width < count + 1) width *= 2;
 const size_t root = width / 2 - 1;
 clear_path(nodes, sender, root);
 size_t nsteps = 0;
 for(size_t child = sender; child != root;) {
  size_t p = parent_index(child);
  size_t sibling = child < p ? p + (p - child) : p - (child - p);
  if(nsteps == mls_levels || !tree_resolution(nodes, sibling, &steps[nsteps])) return 0;
  if(steps[nsteps].nresolution) {
   steps[nsteps].sibling = sibling;
   steps[nsteps++].parent = p;
  }
  child = p;
 }
 if(!nsteps) return 0;
 const uint8_t *start = CBS_data(&path);
 CBS sig_at, sig, wire, nodes_wire, leaf_parent;
 if(!parse_tree_leaf(&path, &fresh, &sig_at, &sig, nullptr) || fresh.id != nodes[sender].id || CRYPTO_memcmp(CBS_data(&fresh.signing_key), signer, 65)) return 0;
 CBS_init(&nodes[sender].raw, start, (size_t)(CBS_data(&path) - start));
 if(!path_leaf_binding(nodes[sender].raw, &leaf_parent) || CBS_len(&leaf_parent) != 32 || !mls_v(&path, &nodes_wire) || CBS_len(&path)) return 0;
 CBS address = {}, encrypted = {};
 size_t first_key = 0, decrypt_index = mls_nodes;
 for(size_t i = 0; i < nsteps; ++i) {
  struct path_step *s = &steps[i];
  if(!mls_v(&nodes_wire, &s->pub) || CBS_len(&s->pub) != 65 || !mls_v(&nodes_wire, &wire)) return 0;
  for(size_t j = 0; j < s->nresolution; ++j) {
   const size_t node = s->resolution[j];
   if(!(node & 1) && joiner_mask && mls_has(joiner_mask, node / 2)) continue;
   CBS enc, ct;
   if(!mls_v(&wire, &enc) || CBS_len(&enc) != 65 || !mls_v(&wire, &ct) || CBS_len(&ct) != 48) return 0;
   int have_key = node == own;
   for(size_t k = 0; k < prior->path.count && !have_key; ++k) have_key = prior->path.entries[k].node == node;
   if(have_key && !CBS_len(&address)) {
    address = enc;
    encrypted = ct;
    first_key = i;
    decrypt_index = node;
   }
  }
  if(CBS_len(&wire)) return 0;
 }
 if(CBS_len(&nodes_wire) || !CBS_len(&address)) return 0;
 CBB inputs[2];
 unsigned n = 0;
 for(; n < 2; ++n)
  if(!CBB_init(&inputs[n], 256)) break;
 int ok = n == 2;
 if(!ok) goto done;
 CBB *msg = &inputs[0], *context = &inputs[1];
 ok = CBB_add_bytes(msg, start, (size_t)(CBS_data(&sig_at) - start)) && CBB_add_u8(msg, 8) && CBB_add_u64(msg, prior->group) && CBB_add_u32(msg, sender_leaf);
 CBS tbs;
 CBS_init(&tbs, CBB_data(msg), CBB_len(msg));
 ok = ok && verify_signature(signer, tbs, sig, "MLS 1.0 LeafNodeTBS");
 CBS parent_hash = {};
 for(size_t i = nsteps; i && ok; --i) {
  struct path_step *s = &steps[i - 1];
  ok = rebuild_parent(nodes, s, parent_hash, s->parent_hash);
  CBS_init(&parent_hash, s->parent_hash, 32);
 }
 ok = ok && !CRYPTO_memcmp(CBS_data(&leaf_parent), CBS_data(&parent_hash), 32) && mls_tree_hash(nodes, root, width / 4, next_hash) && CBB_add_u16(context, 1) &&
      CBB_add_u16(context, 2) && CBB_add_u8(context, 8) && CBB_add_u64(context, prior->group) && CBB_add_u64(context, prior->epoch + 1) && CBB_add_u8(context, 32) &&
      CBB_add_bytes(context, next_hash, 32) && CBB_add_u8(context, 32) && CBB_add_bytes(context, prior->confirmed, 32) && append_v(context, prior->extensions);
 if(!ok) goto done;
 CBS ctx;
 CBS_init(&ctx, CBB_data(context), CBB_len(context));
 uint8_t secret[32], next[32];
 EVP_HPKE_KEY ancestor;
 EVP_HPKE_KEY_zero(&ancestor);
 const EVP_HPKE_KEY *decrypt_key = &keys->leaf;
 if(decrypt_index != own) {
  decrypt_key = nullptr;
  for(size_t i = 0; i < prior->path.count; ++i) {
   if(prior->path.entries[i].node != decrypt_index) continue;
   CBS body = nodes[decrypt_index].raw, pub;
   if(mls_v(&body, &pub) && match_node_key(prior->path.entries[i].secret, pub, &ancestor)) decrypt_key = &ancestor;
   break;
  }
 }
 ok = decrypt_key && decrypt_update(decrypt_key, address, encrypted, ctx, secret);
 if(ok) {
  *new_path = (typeof(*new_path)){};
  for(size_t i = 0; i < prior->path.count; ++i) {
   const size_t node = prior->path.entries[i].node;
   if(node >= count || !below(own, node) || !CBS_len(&nodes[node].raw)) continue;
   CBS body = nodes[node].raw, pub;
   if(!mls_v(&body, &pub) || !parent_key_match(prior->path.entries[i].secret, pub)) continue;
   new_path->entries[new_path->count++] = prior->path.entries[i];
  }
 }
 for(size_t i = first_key; i < nsteps && ok; ++i) {
  ok = parent_key_match(secret, steps[i].pub) && expand(next, 32, secret, "path");
  if(ok) {
   if(new_path->count == mls_levels) {
    ok = 0;
    break;
   }
   size_t at = new_path->count++;
   new_path->entries[at].node = steps[i].parent;
   memcpy(new_path->entries[at].secret, secret, 32);
  }
  if(ok) memcpy(secret, next, 32);
 }
 if(ok) ok = write_tree(next_tree, nodes, count);
 if(ok) memcpy(commit_secret, secret, 32);
 EVP_HPKE_KEY_cleanup(&ancestor);
 OPENSSL_cleanse(secret, sizeof(secret));
 OPENSSL_cleanse(next, sizeof(next));
done:
 while(n) CBB_cleanup(&inputs[--n]);
 return ok;
}
struct welcome_info {
 CBS context, tbs, signature, tree, digest, transcript, extensions, confirm;
 uint64_t epoch;
 uint32_t signer;
};
static int parse_welcome_info(CBS info, uint64_t group, struct welcome_info *f) {
 CBS group_id, info_exts;
 uint16_t version, suite;
 uint64_t got_group;
 const uint8_t *start = CBS_data(&info);
 if(!CBS_get_u16(&info, &version) || version != 1 || !CBS_get_u16(&info, &suite) || suite != 2 || !mls_v(&info, &group_id) || CBS_len(&group_id) != 8 ||
    !CBS_get_u64(&group_id, &got_group) || got_group != group || !CBS_get_u64(&info, &f->epoch) || !f->epoch || !mls_v(&info, &f->digest) || CBS_len(&f->digest) != 32 ||
    !mls_v(&info, &f->transcript) || CBS_len(&f->transcript) != 32 || !mls_v(&info, &f->extensions))
  return 0;
 CBS_init(&f->context, start, (size_t)(CBS_data(&info) - start));
 if(!mls_v(&info, &info_exts) || !mls_v(&info, &f->confirm) || CBS_len(&f->confirm) != 32 || !CBS_get_u32(&info, &f->signer)) return 0;
 CBS_init(&f->tbs, start, (size_t)(CBS_data(&info) - start));
 return mls_v(&info, &f->signature) && !CBS_len(&info) && tree_bytes(info_exts, &f->tree);
}
static int wire_context(CBB *out, uint64_t group, uint64_t epoch, const uint8_t tree[32], CBS transcript, CBS ext) {
 return CBB_add_u16(out, 1) && CBB_add_u16(out, 2) && CBB_add_u8(out, 8) && CBB_add_u64(out, group) && CBB_add_u64(out, epoch) && CBB_add_u8(out, 32) &&
        CBB_add_bytes(out, tree, 32) && append_v(out, transcript) && append_v(out, ext);
}
static int make_epoch(const uint8_t joiner[32], CBS ctx, uint8_t epoch[32]) {
 uint8_t zeros[32] = {}, member[32];
 size_t n;
 const int ok = HKDF_extract(member, &n, EVP_sha256(), zeros, 32, joiner, 32) && n == 32 && expand_ctx(epoch, 32, member, "epoch", ctx);
 OPENSSL_cleanse(member, sizeof(member));
 return ok;
}
static int commit_keys(const uint8_t init[32], const uint8_t commit[32], CBS ctx, uint8_t joiner[32], uint8_t epoch[32]) {
 uint8_t pre[32];
 size_t n;
 const int ok = HKDF_extract(pre, &n, EVP_sha256(), commit, 32, init, 32) && n == 32 && expand_ctx(joiner, 32, pre, "joiner", ctx) && make_epoch(joiner, ctx, epoch);
 OPENSSL_cleanse(pre, sizeof(pre));
 return ok;
}
static int export_audio(const uint8_t epoch[32], uint64_t user, uint8_t out[16]) {
 uint8_t exporter[32], label[32], encoded_user[8], digest[32];
 CBS hash;
 for(unsigned i = 0; i < 8; ++i) encoded_user[i] = (uint8_t)(user >> (8 * i));
 SHA256(encoded_user, sizeof(encoded_user), digest);
 CBS_init(&hash, digest, 32);
 const int ok = expand(exporter, 32, epoch, "exporter") && expand(label, 32, exporter, "Discord Secure Frames v0") && expand_ctx(out, 16, label, "exported", hash);
 OPENSSL_cleanse(exporter, sizeof(exporter));
 OPENSSL_cleanse(label, sizeof(label));
 return ok;
}
static int confirm_hash(const uint8_t epoch[32], CBS transcript, uint8_t tag[32]) {
 uint8_t key[32];
 unsigned n;
 const int ok = expand(key, 32, epoch, "confirm") && HMAC(EVP_sha256(), key, 32, CBS_data(&transcript), CBS_len(&transcript), tag, &n) && n == 32;
 OPENSSL_cleanse(key, sizeof(key));
 return ok;
}
static void interim_hash(CBS transcript, const uint8_t confirm[32], uint8_t out[32]) {
 const uint8_t length = 32;
 SHA256_CTX sha;
 SHA256_Init(&sha);
 if(CBS_len(&transcript)) SHA256_Update(&sha, CBS_data(&transcript), CBS_len(&transcript));
 SHA256_Update(&sha, &length, 1);
 SHA256_Update(&sha, confirm, 32);
 SHA256_Final(out, &sha);
}
static int welcome_epoch(CBS secrets, const struct welcome_info *fields, uint64_t group, uint64_t user, uint8_t media_secret[16], struct mls_epoch *state) {
 CBS joiner;
 if(!mls_v(&secrets, &joiner) || CBS_len(&joiner) != 32) return 0;
 uint8_t epoch_key[32], confirm_actual[32];
 int ok = make_epoch(CBS_data(&joiner), fields->context, epoch_key) && confirm_hash(epoch_key, fields->transcript, confirm_actual) &&
          !CRYPTO_memcmp(confirm_actual, CBS_data(&fields->confirm), 32) && export_audio(epoch_key, user, media_secret);
 if(ok && state) {
  interim_hash(fields->transcript, CBS_data(&fields->confirm), state->interim);
  state->context = fields->context;
  state->extensions = fields->extensions;
  state->tree = fields->tree;
  state->group = group;
  state->epoch = fields->epoch;
  memcpy(state->confirmed, CBS_data(&fields->transcript), 32);
  ok = expand(state->init, 32, epoch_key, "init") && expand(state->membership, 32, epoch_key, "membership");
 }
 OPENSSL_cleanse(epoch_key, sizeof(epoch_key));
 OPENSSL_cleanse(confirm_actual, sizeof(confirm_actual));
 return ok;
}
static int proposal_package(CBS *wire, uint64_t *user, CBS *added_leaf) {
 const uint8_t *kp_start = CBS_data(wire);
 CBS init, ext, kp_sig, leaf_sig, leaf_sig_start, signed_part;
 uint16_t version, suite;
 if(!CBS_get_u16(wire, &version) || version != 1 || !CBS_get_u16(wire, &suite) || suite != 2 || !mls_v(wire, &init) || CBS_len(&init) != 65) return 0;
 const uint8_t *leaf_start = CBS_data(wire);
 struct mls_tree_node node = {};
 uint8_t source;
 if(!parse_tree_leaf(wire, &node, &leaf_sig_start, &leaf_sig, &source) || source != 1) return 0;
 CBS leaf_pub_span, leaf_pub;
 CBS_init(&leaf_pub_span, leaf_start, (size_t)(CBS_data(wire) - leaf_start));
 if(!mls_v(&leaf_pub_span, &leaf_pub) || !CRYPTO_memcmp(CBS_data(&leaf_pub), CBS_data(&init), 65)) return 0;
 const uint8_t *leaf_end = CBS_data(wire);
 if(!mls_v(wire, &ext) || CBS_len(&ext)) return 0;
 CBS_init(&signed_part, leaf_start, (size_t)(CBS_data(&leaf_sig_start) - leaf_start));
 const uint8_t *key = CBS_data(&node.signing_key);
 if(!verify_signature(key, signed_part, leaf_sig, "MLS 1.0 LeafNodeTBS")) return 0;
 CBS_init(&signed_part, kp_start, (size_t)(CBS_data(wire) - kp_start));
 if(!mls_v(wire, &kp_sig) || !verify_signature(key, signed_part, kp_sig, "MLS 1.0 KeyPackageTBS")) return 0;
 *user = node.id;
 if(added_leaf) CBS_init(added_leaf, leaf_start, (size_t)(leaf_end - leaf_start));
 return 1;
}
static int read_proposal(CBS *input, const uint8_t sender_key[65], uint64_t group, uint64_t epoch, uint16_t *kind, uint64_t *target, uint8_t reference[32], CBS *added_leaf,
                         CBS *key_package) {
 CBS wire = *input;
 const uint8_t *start = CBS_data(&wire);
 uint16_t version, format, proposal;
 uint8_t sender, type;
 uint32_t sender_index;
 uint64_t wire_group, wire_epoch, who;
 CBS group_bytes, data, sig, tbs, hash_bytes, label;
 if(!CBS_get_u16(&wire, &version) || version != 1 || !CBS_get_u16(&wire, &format) || format != 1 || !mls_v(&wire, &group_bytes) || CBS_len(&group_bytes) != 8 ||
    !CBS_get_u64(&group_bytes, &wire_group) || wire_group != group || !CBS_get_u64(&wire, &wire_epoch) || wire_epoch != epoch || !CBS_get_u8(&wire, &sender) || sender != 2 ||
    !CBS_get_u32(&wire, &sender_index) || sender_index || !mls_v(&wire, &data) || CBS_len(&data) || !CBS_get_u8(&wire, &type) || type != 2 || !CBS_get_u16(&wire, &proposal))
  return 0;
 CBS pending_leaf = {}, pending_package = {};
 switch(proposal) {
 case 1: {
  const uint8_t *package_start = CBS_data(&wire);
  if(!proposal_package(&wire, &who, &pending_leaf)) return 0;
  CBS_init(&pending_package, package_start, (size_t)(CBS_data(&wire) - package_start));
  break;
 }
 case 3: {
  uint32_t leaf;
  if(!CBS_get_u32(&wire, &leaf)) return 0;
  who = leaf;
  break;
 }
 default: return 0;
 }
 CBS_init(&tbs, start, (size_t)(CBS_data(&wire) - start));
 if(!mls_v(&wire, &sig) || !verify_signature(sender_key, tbs, sig, "MLS 1.0 FramedContentTBS")) return 0;
 CBS_init(&hash_bytes, start + 2, (size_t)(CBS_data(&wire) - start - 2));
 CBS_init(&label, (const uint8_t *)"MLS 1.0 Proposal Reference", sizeof("MLS 1.0 Proposal Reference") - 1);
 CBB hash;
 if(!CBB_init(&hash, 256)) return 0;
 const int ok = append_v(&hash, label) && append_v(&hash, hash_bytes) && SHA256(CBB_data(&hash), CBB_len(&hash), reference) != nullptr;
 CBB_cleanup(&hash);
 if(!ok) return 0;
 *kind = proposal;
 *target = who;
 if(added_leaf) *added_leaf = pending_leaf;
 if(key_package) *key_package = pending_package;
 *input = wire;
 return 1;
}
static int is_recognized(uint64_t id, uint64_t own, const uint64_t *ids, size_t count) {
 if(id == own) return 1;
 for(size_t i = 0; i < count; ++i)
  if(ids[i] == id) return 1;
 return 0;
}
static int valid_leaf_sig(CBS raw, uint64_t group, size_t leaf) {
 struct mls_tree_node n = {};
 CBS remaining = raw, sig_at, sig, tbs;
 uint8_t source;
 if(!parse_tree_leaf(&remaining, &n, &sig_at, &sig, &source) || CBS_len(&remaining)) return 0;
 const size_t n_tbs = (size_t)(CBS_data(&sig_at) - CBS_data(&raw));
 CBS_init(&tbs, CBS_data(&raw), n_tbs);
 if(source == 1) return verify_signature(CBS_data(&n.signing_key), tbs, sig, "MLS 1.0 LeafNodeTBS");
 CBB msg;
 if(!CBB_init(&msg, 256)) return 0;
 int ok = CBB_add_bytes(&msg, CBS_data(&raw), n_tbs) && CBB_add_u8(&msg, 8) && CBB_add_u64(&msg, group) && CBB_add_u32(&msg, (uint32_t)leaf);
 CBS_init(&tbs, CBB_data(&msg), CBB_len(&msg));
 ok = ok && verify_signature(CBS_data(&n.signing_key), tbs, sig, "MLS 1.0 LeafNodeTBS");
 CBB_cleanup(&msg);
 return ok;
}
static int same_cbs(CBS a, CBS b) {
 size_t n = CBS_len(&a);
 return n == CBS_len(&b) && (!n || !CRYPTO_memcmp(CBS_data(&a), CBS_data(&b), n));
}
static int welcome_path_keys(CBS secrets, const struct mls_tree_node *nodes, size_t count, size_t own, size_t signer, struct path_key_set *keys) {
 CBS field, path;
 uint8_t present;
 keys->count = 0;
 if(!mls_v(&secrets, &field) || CBS_len(&field) != 32 || !CBS_get_u8(&secrets, &present) || present > 1) return 0;
 if(!present) return 1;
 if(!mls_v(&secrets, &path) || CBS_len(&path) != 32 || own == signer) return 0;
 size_t width = 1;
 while(width < count + 1) width *= 2;
 const size_t root = width / 2 - 1;
 size_t overlap = parent_index(own);
 while(overlap != root && !below(signer, overlap)) overlap = parent_index(overlap);
 uint8_t secret[32], next[32];
 memcpy(secret, CBS_data(&path), 32);
 int ok = 1;
 for(size_t i = overlap;; i = parent_index(i)) {
  CBS raw = nodes[i].raw, pub;
  if(CBS_len(&raw)) {
   if(keys->count) {
    if(!expand(next, 32, secret, "path")) {
     ok = 0;
     break;
    }
    memcpy(secret, next, 32);
   }
   if(keys->count == mls_levels || !mls_v(&raw, &pub) || !parent_key_match(secret, pub)) {
    ok = 0;
    break;
   }
   size_t pos = keys->count++;
   keys->entries[pos].node = i;
   memcpy(keys->entries[pos].secret, secret, 32);
  } else if(i == overlap) {
   ok = 0;
   break;
  }
  if(i == root) break;
 }
 OPENSSL_cleanse(secret, sizeof(secret));
 OPENSSL_cleanse(next, sizeof(next));
 return ok;
}
int mls_admit_welcome(CBS secrets, CBS info, const struct join_keys *keys, uint64_t group, uint64_t user, CBS own_leaf, CBS expected_extensions, const uint64_t *recognized,
                      size_t known_count, uint8_t media[16], struct mls_epoch *state) {
 struct welcome_info f;
 struct mls_tree_node nodes[mls_nodes] = {};
 size_t count, self = mls_nodes;
 if(!parse_welcome_info(info, group, &f) || !same_cbs(f.extensions, expected_extensions) || !parse_tree(f.tree, nodes, &count) || f.signer >= (count + 1) / 2 ||
    !CBS_len(&nodes[2u * f.signer].signing_key))
  return 0;
 for(size_t i = 0; i < count; i += 2) {
  if(!CBS_len(&nodes[i].raw)) continue;
  if(!is_recognized(nodes[i].id, user, recognized, known_count) || !valid_leaf_sig(nodes[i].raw, group, i / 2)) return 0;
  if(nodes[i].id == user) {
   if(self != mls_nodes || !same_cbs(own_leaf, nodes[i].raw)) return 0;
   self = i;
  }
  for(size_t j = 0; j < i; j += 2)
   if(CBS_len(&nodes[j].raw) && (nodes[i].id == nodes[j].id || same_cbs(nodes[i].signing_key, nodes[j].signing_key))) return 0;
 }
 struct mls_epoch candidate = {};
 uint8_t key[16];
 int ok = self != mls_nodes && verify_welcome_tree(f.digest, nodes, count, self, keys) &&
          verify_signature(CBS_data(&nodes[2u * f.signer].signing_key), f.tbs, f.signature, "MLS 1.0 GroupInfoTBS") && welcome_epoch(secrets, &f, group, user, key, &candidate) &&
          welcome_path_keys(secrets, nodes, count, self, 2u * f.signer, &candidate.path);
 if(ok) {
  *state = candidate;
  memcpy(media, key, sizeof(key));
 }
 OPENSSL_cleanse(&candidate, sizeof(candidate));
 OPENSSL_cleanse(key, sizeof(key));
 return ok;
}
static size_t proposal_index(const struct dave_proposal *items, size_t n, const uint8_t ref[32]) {
 for(size_t i = 0; i < n; ++i)
  if(!CRYPTO_memcmp(ref, items[i].reference, 32)) return i;
 return n;
}
static int proposal_refs(const struct dave_proposals *q, CBS refs, struct mls_set *subset) {
 *subset = (struct mls_set){};
 while(CBS_len(&refs)) {
  CBS ref;
  if(!mls_v(&refs, &ref) || CBS_len(&ref) != 32) return 0;
  const size_t i = proposal_index(q->items, q->count, CBS_data(&ref));
  if(i == q->count || mls_has(subset, i)) return 0;
  mls_mark(subset, i);
 }
 return 1;
}
int proposals_known(const struct dave_proposals *queue, uint64_t self, const uint64_t *recognized, size_t known_count) {
 for(size_t i = 0; i < queue->count; ++i) {
  const struct dave_proposal *p = &queue->items[i];
  if(p->kind == 1 && !is_recognized(p->target, self, recognized, known_count)) return 0;
 }
 return 1;
}
void proposals_free(struct dave_proposals *q) {
 for(size_t i = 0; i < q->count; ++i) OPENSSL_free(q->items[i].package);
 OPENSSL_free(q->items);
 *q = (struct dave_proposals){};
}
int proposals_apply(struct dave_proposals *q, CBS batch, const uint8_t sender_key[65], uint64_t group, uint64_t epoch, uint64_t self, const uint64_t *recognized,
                    size_t known_count) {
 uint8_t revoke;
 CBS proposals;
 if(q->count > mls_leaves || !CBS_get_u8(&batch, &revoke) || revoke > 1 || !mls_v(&batch, &proposals) || CBS_len(&batch)) return 0;
 if(revoke) {
  struct mls_set mask;
  if(!proposal_refs(q, proposals, &mask)) return 0;
  size_t kept = 0;
  for(size_t i = 0; i < q->count; ++i) {
   if(mls_has(&mask, i)) OPENSSL_free(q->items[i].package);
   else q->items[kept++] = q->items[i];
  }
  q->count = kept;
  if(!kept) {
   OPENSSL_free(q->items);
   q->items = nullptr;
  }
  return 1;
 }
 struct dave_proposal staged[mls_leaves] = {};
 size_t n = 0;
 while(CBS_len(&proposals)) {
  if(n + q->count == mls_leaves) goto invalid;
  struct dave_proposal *step = &staged[n];
  CBS package, leaf;
  if(!read_proposal(&proposals, sender_key, group, epoch, &step->kind, &step->target, step->reference, &leaf, &package) ||
     (step->kind == 1 && !is_recognized(step->target, self, recognized, known_count)) || proposal_index(q->items, q->count, step->reference) != q->count ||
     proposal_index(staged, n, step->reference) != n)
   goto invalid;
  if(CBS_len(&package)) {
   step->package_len = CBS_len(&package);
   step->leaf_offset = (size_t)(CBS_data(&leaf) - CBS_data(&package));
   step->leaf_len = CBS_len(&leaf);
   step->package = OPENSSL_memdup(CBS_data(&package), step->package_len);
   if(!step->package) goto invalid;
  }
  ++n;
 }
 if(n) {
  struct dave_proposal *next = OPENSSL_realloc(q->items, (n + q->count) * sizeof(*next));
  if(!next) goto invalid;
  q->items = next;
  memcpy(q->items + q->count, staged, n * sizeof(*staged));
  q->count += n;
 }
 return 1;
invalid:
 while(n) OPENSSL_free(staged[--n].package);
 return 0;
}
static int read_commit_prefix(CBS *wire, const struct mls_epoch *state, uint32_t *who, CBS *refs) {
 uint16_t version, format;
 uint8_t sender, type;
 uint64_t group, epoch;
 CBS gid, aad;
 return CBS_get_u16(wire, &version) && version == 1 && CBS_get_u16(wire, &format) && format == 1 && mls_v(wire, &gid) && CBS_len(&gid) == 8 && CBS_get_u64(&gid, &group) &&
        group == state->group && CBS_get_u64(wire, &epoch) && epoch == state->epoch && epoch != UINT64_MAX && CBS_get_u8(wire, &sender) && sender == 1 && CBS_get_u32(wire, who) &&
        mls_v(wire, &aad) && !CBS_len(&aad) && CBS_get_u8(wire, &type) && type == 3 && mls_v(wire, refs);
}
static int batch_order(const struct dave_proposals *q, CBS refs, size_t order[mls_leaves]) {
 if(!q->count || q->count > mls_leaves) return 0;
 size_t n = 0;
 struct mls_set seen = {};
 while(CBS_len(&refs)) {
  CBS ref;
  uint8_t type;
  if(!CBS_get_u8(&refs, &type) || type != 2 || !mls_v(&refs, &ref) || CBS_len(&ref) != 32) return 0;
  size_t i = proposal_index(q->items, q->count, CBS_data(&ref));
  if(i == q->count || mls_has(&seen, i)) return 0;
  mls_mark(&seen, i);
  order[n++] = i;
 }
 return n == q->count;
}
static int apply_queue(struct mls_tree_node nodes[mls_nodes], size_t count, const struct dave_proposals *q, const size_t order[mls_leaves], uint32_t sender, CBB *out,
                       uint8_t hash[32], struct mls_set *joiners, int *needs_path) {
 size_t width = 1;
 while(width < count + 1) width *= 2;
 for(size_t i = 0; i < q->count; ++i) {
  const struct dave_proposal *p = &q->items[order[i]];
  if(p->kind == 1) continue;
  if(p->kind != 3 || p->target >= (count + 1) / 2 || p->target == sender || !CBS_len(&nodes[2u * p->target].raw)) return 0;
  clear_path(nodes, 2u * p->target, width / 2 - 1);
  nodes[2u * p->target] = (struct mls_tree_node){};
  *needs_path = 1;
 }
 CBB storage[2];
 if(!CBB_init(&storage[0], 512)) return 0;
 int ok = write_tree(&storage[0], nodes, count);
 unsigned current = 0;
 size_t additions = 0;
 for(size_t i = 0; i < q->count && ok; ++i) {
  const struct dave_proposal *p = &q->items[order[i]];
  if(p->kind != 1) continue;
  CBS input, leaf;
  CBS_init(&input, CBB_data(&storage[current]), CBB_len(&storage[current]));
  CBS_init(&leaf, p->package + p->leaf_offset, p->leaf_len);
  memset(nodes, 0, mls_nodes * sizeof(*nodes));
  if(!parse_tree(input, nodes, &count)) {
   ok = 0;
   break;
  }
  size_t slot = 0;
  while(slot < count && CBS_len(&nodes[slot].raw)) slot += 2;
  if(slot >= mls_nodes || !CBB_init(&storage[current ^ 1], 512)) {
   ok = 0;
   break;
  }
  mls_mark(joiners, slot / 2);
  ok = tree_add_hash(input, leaf, hash, &storage[current ^ 1]);
  CBB_cleanup(&storage[current]);
  current ^= 1;
  ++additions;
  memset(nodes, 0, mls_nodes * sizeof(*nodes));
 }
 if(ok && !additions) {
  while(count && !CBS_len(&nodes[count - 1].raw)) --count;
  width = 1;
  while(width < count + 1) width *= 2;
  ok = mls_tree_hash(nodes, width / 2 - 1, width / 4, hash);
 }
 if(ok) ok = CBB_add_bytes(out, CBB_data(&storage[current]), CBB_len(&storage[current]));
 CBB_cleanup(&storage[current]);
 return ok;
}
int mls_dave_commit(CBS wire, const struct mls_epoch *previous, const struct dave_proposals *queue, const struct join_keys *keys, uint64_t user, uint8_t media_secret[16],
                    struct mls_epoch *next, CBB *next_ctx, CBB *next_tree) {
 const uint8_t *start = CBS_data(&wire);
 uint8_t path;
 uint32_t who;
 CBS refs, sig, confirm, membership, tbs, ctx, transcript_bytes, mac_prefix;
 if(!read_commit_prefix(&wire, previous, &who, &refs) || !CBS_get_u8(&wire, &path) || path > 1) return 0;
 size_t order[mls_leaves], count;
 struct mls_tree_node nodes[mls_nodes] = {};
 if(!batch_order(queue, refs, order) || !parse_tree(previous->tree, nodes, &count) || who >= (count + 1) / 2 || !CBS_len(&nodes[2u * who].signing_key)) return 0;
 const uint8_t *signer = CBS_data(&nodes[2u * who].signing_key);
 CBS path_body = {};
 if(path) {
  const uint8_t *path_start = CBS_data(&wire);
  struct mls_tree_node fresh = {};
  CBS path_nodes;
  if(!parse_tree_leaf(&wire, &fresh, nullptr, nullptr, nullptr) || !mls_v(&wire, &path_nodes)) return 0;
  CBS_init(&path_body, path_start, (size_t)(CBS_data(&wire) - path_start));
 }
 const uint8_t *auth_start = CBS_data(&wire);
 if(!mls_v(&wire, &sig)) return 0;
 const uint8_t *after_sig = CBS_data(&wire);
 if(!mls_v(&wire, &confirm) || CBS_len(&confirm) != 32) return 0;
 CBS_init(&mac_prefix, auth_start, (size_t)(CBS_data(&wire) - auth_start));
 if(!mls_v(&wire, &membership) || CBS_len(&membership) != 32 || CBS_len(&wire)) return 0;
 CBB input;
 if(!CBB_init(&input, 256)) return 0;
 int ok = CBB_add_bytes(&input, start, (size_t)(auth_start - start)) && CBB_add_bytes(&input, CBS_data(&previous->context), CBS_len(&previous->context));
 if(ok) {
  CBS_init(&tbs, CBB_data(&input), CBB_len(&input));
  ok = verify_signature(signer, tbs, sig, "MLS 1.0 FramedContentTBS");
 }
 uint8_t mac[32];
 unsigned mac_n;
 ok = ok && CBB_add_bytes(&input, CBS_data(&mac_prefix), CBS_len(&mac_prefix)) && HMAC(EVP_sha256(), previous->membership, 32, CBB_data(&input), CBB_len(&input), mac, &mac_n) &&
      mac_n == 32 && !CRYPTO_memcmp(mac, CBS_data(&membership), 32);
 CBB_cleanup(&input);
 if(!ok) return 0;
 uint8_t next_tree_hash[32], commit_secret[32] = {};
 struct path_key_set new_path = {};
 CBB prepared;
 struct mls_set joiner_mask = {};
 int requires_path = 0;
 if(!CBB_init(&prepared, 512)) return 0;
 ok = apply_queue(nodes, count, queue, order, who, &prepared, next_tree_hash, &joiner_mask, &requires_path) && (!requires_path || path);
 if(ok && path) {
  CBS proposed;
  CBS_init(&proposed, CBB_data(&prepared), CBB_len(&prepared));
  ok = apply_update_path(previous, keys, signer, who, proposed, &joiner_mask, path_body, next_tree_hash, commit_secret, &new_path, next_tree);
 } else if(ok) {
  ok = CBB_add_bytes(next_tree, CBB_data(&prepared), CBB_len(&prepared));
 }
 CBB_cleanup(&prepared);
 if(!ok) return 0;
 uint8_t transcript[32];
 SHA256_CTX sha;
 SHA256_Init(&sha);
 SHA256_Update(&sha, previous->interim, 32);
 SHA256_Update(&sha, start + 2, (size_t)(after_sig - start - 2));
 SHA256_Final(transcript, &sha);
 if(!CBB_init(&input, 256)) return 0;
 CBS_init(&transcript_bytes, transcript, sizeof(transcript));
 ok = wire_context(&input, previous->group, previous->epoch + 1, next_tree_hash, transcript_bytes, previous->extensions);
 if(!ok) {
  CBB_cleanup(&input);
  return 0;
 }
 CBS_init(&ctx, CBB_data(&input), CBB_len(&input));
 uint8_t joiner[32], epoch_key[32];
 ok = commit_keys(previous->init, commit_secret, ctx, joiner, epoch_key) && confirm_hash(epoch_key, transcript_bytes, mac) && !CRYPTO_memcmp(mac, CBS_data(&confirm), 32) &&
      export_audio(epoch_key, user, media_secret);
 if(ok) {
  ok = CBB_add_bytes(next_ctx, CBS_data(&ctx), CBS_len(&ctx)) && expand(next->init, 32, epoch_key, "init") && expand(next->membership, 32, epoch_key, "membership");
  if(ok) {
   next->group = previous->group;
   next->epoch = previous->epoch + 1;
   memcpy(next->confirmed, transcript, 32);
   interim_hash(transcript_bytes, CBS_data(&confirm), next->interim);
   CBS_init(&next->context, CBB_data(next_ctx), CBB_len(next_ctx));
   CBS_init(&next->tree, CBB_data(next_tree), CBB_len(next_tree));
   next->extensions = previous->extensions;
   next->path = path ? new_path : previous->path;
  }
 }
 CBB_cleanup(&input);
 OPENSSL_cleanse(commit_secret, sizeof(commit_secret));
 OPENSSL_cleanse(&new_path, sizeof(new_path));
 OPENSSL_cleanse(joiner, sizeof(joiner));
 OPENSSL_cleanse(epoch_key, sizeof(epoch_key));
 return ok;
}
static int key_reference(CBS package, uint8_t out[32]) {
 CBB hash;
 if(!CBB_init(&hash, 512)) return 0;
 CBS label;
 CBS_init(&label, (const uint8_t *)"MLS 1.0 KeyPackage Reference", sizeof("MLS 1.0 KeyPackage Reference") - 1);
 const int ok = append_v(&hash, label) && append_v(&hash, package) && SHA256(CBB_data(&hash), CBB_len(&hash), out) != nullptr;
 CBB_cleanup(&hash);
 return ok;
}
struct welcome_recipient {
 CBS package, init_pub;
 const uint8_t *path;
};
static int welcome_entry(CBB *out, CBS context, const struct welcome_recipient *recipient, const uint8_t joiner[32]) {
 CBS label, entry;
 CBB msg;
 if(!CBB_init(&msg, 256)) return 0;
 uint8_t gs[68], ct[84], enc[65], ref[32];
 size_t p = 0, enc_n, ct_n;
 gs[p++] = 32;
 memcpy(gs + p, joiner, 32);
 p += 32;
 gs[p++] = recipient->path != nullptr;
 if(recipient->path) {
  gs[p++] = 32;
  memcpy(gs + p, recipient->path, 32);
  p += 32;
 }
 gs[p++] = 0;
 EVP_HPKE_CTX hpke;
 EVP_HPKE_CTX_zero(&hpke);
 CBS_init(&label, (const uint8_t *)"MLS 1.0 Welcome", sizeof("MLS 1.0 Welcome") - 1);
 int ok = append_v(&msg, label) && append_v(&msg, context) &&
          EVP_HPKE_CTX_setup_sender(&hpke, enc, &enc_n, sizeof(enc), EVP_hpke_p256_hkdf_sha256(), EVP_hpke_hkdf_sha256(), EVP_hpke_aes_128_gcm(), CBS_data(&recipient->init_pub),
                                    CBS_len(&recipient->init_pub), CBB_data(&msg), CBB_len(&msg)) &&
          EVP_HPKE_CTX_seal(&hpke, ct, &ct_n, sizeof(ct), gs, p, nullptr, 0);
 EVP_HPKE_CTX_cleanup(&hpke);
 OPENSSL_cleanse(gs, sizeof(gs));
 CBB_cleanup(&msg);
 if(!ok || !key_reference(recipient->package, ref) || !CBB_add_u8(out, 32) || !CBB_add_bytes(out, ref, 32)) return 0;
 CBS_init(&entry, enc, enc_n);
 ok = append_v(out, entry);
 CBS_init(&entry, ct, ct_n);
 return ok && append_v(out, entry);
}
static int make_welcome_many(const struct welcome_recipient *recipients, size_t count, CBS info, const uint8_t joiner[32], CBB *welcome) {
 uint8_t zeros[32] = {}, member[32], secret[32], key[16], nonce[12];
 const size_t expected = CBS_len(&info) + 16;
 uint8_t *encrypted = OPENSSL_malloc(expected);
 size_t n, encrypted_n;
 EVP_AEAD_CTX aes;
 EVP_AEAD_CTX_zero(&aes);
 int ok = encrypted && HKDF_extract(member, &n, EVP_sha256(), zeros, 32, joiner, 32) && n == 32 && expand(secret, 32, member, "welcome") && expand(key, 16, secret, "key") &&
          expand(nonce, 12, secret, "nonce") && EVP_AEAD_CTX_init(&aes, EVP_aead_aes_128_gcm(), key, 16, 16, nullptr) &&
          EVP_AEAD_CTX_seal(&aes, encrypted, &encrypted_n, expected, nonce, 12, CBS_data(&info), CBS_len(&info), nullptr, 0);
 EVP_AEAD_CTX_cleanup(&aes);
 OPENSSL_cleanse(member, sizeof(member));
 OPENSSL_cleanse(secret, sizeof(secret));
 OPENSSL_cleanse(key, sizeof(key));
 if(ok) {
  CBB entries;
  ok = CBB_init(&entries, 256);
  if(ok) {
   CBS context, wire;
   CBS_init(&context, encrypted, encrypted_n);
   for(size_t i = 0; i < count && ok; ++i) ok = welcome_entry(&entries, context, &recipients[i], joiner);
   CBS_init(&wire, CBB_data(&entries), CBB_len(&entries));
   ok = ok && CBB_add_u16(welcome, 2) && append_v(welcome, wire) && append_v(welcome, context);
   CBB_cleanup(&entries);
  }
 }
 OPENSSL_clear_free(encrypted, expected);
 return ok;
}
static int encrypt_path(CBB *out, CBS peer, CBS ctx, const uint8_t secret[32]) {
 CBS label;
 CBS_init(&label, (const uint8_t *)"MLS 1.0 UpdatePathNode", sizeof("MLS 1.0 UpdatePathNode") - 1);
 CBB msg;
 if(!CBB_init(&msg, 256)) return 0;
 uint8_t enc[65], ct[48];
 size_t enc_n, ct_n;
 EVP_HPKE_CTX hpke;
 EVP_HPKE_CTX_zero(&hpke);
 int ok = append_v(&msg, label) && append_v(&msg, ctx) &&
          EVP_HPKE_CTX_setup_sender(&hpke, enc, &enc_n, sizeof(enc), EVP_hpke_p256_hkdf_sha256(), EVP_hpke_hkdf_sha256(), EVP_hpke_aes_128_gcm(), CBS_data(&peer), CBS_len(&peer),
                                    CBB_data(&msg), CBB_len(&msg)) &&
          EVP_HPKE_CTX_seal(&hpke, ct, &ct_n, sizeof(ct), secret, 32, nullptr, 0);
 CBS a, b;
 if(ok) {
  CBS_init(&a, enc, enc_n);
  CBS_init(&b, ct, ct_n);
  ok = append_v(out, a) && append_v(out, b);
 }
 EVP_HPKE_CTX_cleanup(&hpke);
 CBB_cleanup(&msg);
 return ok;
}
static int produce_leaf(CBB *out, CBS old, const uint8_t pub[65], CBS ph, EVP_PKEY *signer, uint64_t group, uint32_t index) {
 uint16_t credential;
 uint8_t old_source;
 CBS field, extensions;
 if(!mls_v(&old, &field)) return 0;
 const uint8_t *prefix_start = CBS_data(&old);
 if(!mls_v(&old, &field) || !CBS_get_u16(&old, &credential) || credential != 1 || !mls_v(&old, &field)) return 0;
 for(size_t i = 0; i < 5; ++i)
  if(!mls_v(&old, &field)) return 0;
 const size_t prefix = (size_t)(CBS_data(&old) - prefix_start);
 if(!CBS_get_u8(&old, &old_source) || old_source < 1 || old_source > 3 || (old_source == 1 && !CBS_skip(&old, 16)) || (old_source == 3 && !mls_v(&old, &field)) ||
    !mls_v(&old, &extensions) || !mls_v(&old, &field) || CBS_len(&old))
  return 0;
 CBS pub_view;
 CBS_init(&pub_view, pub, 65);
 if(!append_v(out, pub_view) || !CBB_add_bytes(out, prefix_start, prefix) || !CBB_add_u8(out, 3) || !append_v(out, ph) || !append_v(out, extensions)) return 0;
 CBB msg;
 if(!CBB_init(&msg, 256)) return 0;
 int ok = CBB_add_bytes(&msg, CBB_data(out), CBB_len(out)) && CBB_add_u8(&msg, 8) && CBB_add_u64(&msg, group) && CBB_add_u32(&msg, index) &&
          labeled_signature(out, signer, "LeafNodeTBS", CBB_data(&msg), CBB_len(&msg));
 CBB_cleanup(&msg);
 return ok;
}
static int produce_path(const struct mls_epoch *previous, const struct join_keys *keys, CBS tree, size_t self, const struct mls_set *joins, EVP_HPKE_KEY *next_leaf,
                        struct path_key_set *path_keys, CBB *path, CBB *next_tree, uint8_t tree_hash[32], uint8_t commit_secret[32]) {
 struct mls_tree_node nodes[mls_nodes] = {};
 struct path_step steps[mls_levels] = {};
 size_t count, width = 1, used = 0;
 if(!parse_tree(tree, nodes, &count) || self >= count || !CBS_len(&nodes[self].raw)) return 0;
 while(width < count + 1) width *= 2;
 const size_t root = width / 2 - 1;
 clear_path(nodes, self, root);
 for(size_t child = self; child != root;) {
  size_t parent = parent_index(child);
  size_t sibling = child < parent ? parent + (parent - child) : parent - (child - parent);
  if(used >= mls_levels || !tree_resolution(nodes, sibling, &steps[used])) return 0;
  if(steps[used].nresolution) {
   steps[used].parent = parent;
   steps[used++].sibling = sibling;
  }
  child = parent;
 }
 uint8_t seed[32], next[32], leaf_pub[65], parent_pub[mls_levels][65];
 EVP_HPKE_KEY nkey;
 EVP_HPKE_KEY_zero(&nkey);
 EVP_HPKE_KEY_zero(next_leaf);
 path_keys->count = 0;
 int ok = RAND_bytes(seed, sizeof(seed)) && node_key_from(seed, next_leaf, leaf_pub);
 for(size_t i = 0; i < used && ok; ++i) {
  ok = expand(next, 32, seed, "path") && node_key_from(next, &nkey, parent_pub[i]);
  EVP_HPKE_KEY_cleanup(&nkey);
  EVP_HPKE_KEY_zero(&nkey);
  if(ok) {
   memcpy(seed, next, 32);
   memcpy(path_keys->entries[i].secret, seed, 32);
   path_keys->entries[i].node = steps[i].parent;
   CBS_init(&steps[i].pub, parent_pub[i], 65);
   ++path_keys->count;
  }
 }
 CBS ph = {};
 for(size_t i = used; i && ok; --i) {
  ok = rebuild_parent(nodes, &steps[i - 1], ph, steps[i - 1].parent_hash);
  CBS_init(&ph, steps[i - 1].parent_hash, 32);
 }
 if(ok) ok = expand(commit_secret, 32, seed, "path") && produce_leaf(path, nodes[self].raw, leaf_pub, ph, keys->signer, previous->group, (uint32_t)(self / 2));
 OPENSSL_cleanse(seed, sizeof(seed));
 OPENSSL_cleanse(next, sizeof(next));
 if(!ok) goto fail;
 CBS_init(&nodes[self].raw, CBB_data(path), CBB_len(path));
 if(!mls_tree_hash(nodes, root, width / 4, tree_hash) || !write_tree(next_tree, nodes, count)) goto fail;
 CBB context, encoded;
 if(!CBB_init(&context, 256)) goto fail;
 if(!CBB_init(&encoded, 256)) {
  CBB_cleanup(&context);
  goto fail;
 }
 CBS transcript, ctx, wire;
 CBS_init(&transcript, previous->confirmed, 32);
 ok = wire_context(&context, previous->group, previous->epoch + 1, tree_hash, transcript, previous->extensions);
 CBS_init(&ctx, CBB_data(&context), CBB_len(&context));
 for(size_t i = 0; i < used && ok; ++i) {
  CBB children;
  if(!CBB_init(&children, 256)) {
   ok = 0;
   break;
  }
  for(size_t j = 0; j < steps[i].nresolution && ok; ++j) {
   size_t node = steps[i].resolution[j];
   if(!(node & 1) && mls_has(joins, node / 2)) continue;
   CBS raw = nodes[node].raw, pub;
   ok = mls_v(&raw, &pub) && encrypt_path(&children, pub, ctx, path_keys->entries[i].secret);
  }
  CBS children_wire;
  CBS_init(&children_wire, CBB_data(&children), CBB_len(&children));
  ok = ok && append_v(&encoded, steps[i].pub) && append_v(&encoded, children_wire);
  CBB_cleanup(&children);
 }
 CBS_init(&wire, CBB_data(&encoded), CBB_len(&encoded));
 ok = ok && append_v(path, wire);
 CBB_cleanup(&encoded);
 CBB_cleanup(&context);
 if(ok) return 1;
fail:
 EVP_HPKE_KEY_cleanup(next_leaf);
 EVP_HPKE_KEY_zero(next_leaf);
 OPENSSL_cleanse(path_keys, sizeof(*path_keys));
 OPENSSL_cleanse(commit_secret, 32);
 return 0;
}
static int welcome_for_queue(const struct dave_proposals *queue, CBS tree, CBS ctx, const struct path_key_set *paths, size_t self, EVP_PKEY *sig, const uint8_t tag[32],
                             const uint8_t joiner[32], CBB *welcome) {
 struct mls_tree_node nodes[mls_nodes] = {};
 size_t n_nodes, nrec = 0;
 struct welcome_recipient rec[mls_leaves];
 if(!parse_tree(tree, nodes, &n_nodes)) return 0;
 for(size_t i = 0; i < queue->count; ++i) {
  const struct dave_proposal *p = &queue->items[i];
  if(p->kind != 1) continue;
  struct welcome_recipient *r = &rec[nrec++];
  CBS_init(&r->package, p->package, p->package_len);
  CBS reader = r->package;
  if(!CBS_skip(&reader, 4) || !mls_v(&reader, &r->init_pub) || CBS_len(&r->init_pub) != 65) return 0;
  size_t node = 0;
  for(; node < n_nodes; node += 2)
   if(nodes[node].id == p->target && CBS_len(&nodes[node].raw)) break;
  if(node >= n_nodes || node == self) return 0;
  r->path = nullptr;
  for(size_t j = 0; j < paths->count; ++j) {
   if(below(node, paths->entries[j].node)) {
    r->path = paths->entries[j].secret;
    break;
   }
  }
 }
 if(!nrec) return 1;
 CBB b[3];
 unsigned n = 0;
 for(; n < 3; ++n)
  if(!CBB_init(&b[n], 512)) break;
 int ok = n == 3;
 if(ok) {
  CBS v;
  ok = append_v(&b[0], tree);
  CBS_init(&v, CBB_data(&b[0]), CBB_len(&b[0]));
  ok = ok && CBB_add_u16(&b[1], 2) && append_v(&b[1], v);
  CBS_init(&v, CBB_data(&b[1]), CBB_len(&b[1]));
  ok = ok && CBB_add_bytes(&b[2], CBS_data(&ctx), CBS_len(&ctx)) && append_v(&b[2], v) && CBB_add_u8(&b[2], 32) && CBB_add_bytes(&b[2], tag, 32) &&
       CBB_add_u32(&b[2], (uint32_t)(self / 2)) && labeled_signature(&b[2], sig, "GroupInfoTBS", CBB_data(&b[2]), CBB_len(&b[2]));
  CBS_init(&v, CBB_data(&b[2]), CBB_len(&b[2]));
  ok = ok && make_welcome_many(rec, nrec, v, joiner, welcome);
 }
 while(n) CBB_cleanup(&b[--n]);
 return ok;
}
int mls_make_commit(const struct mls_epoch *prior, const struct dave_proposals *queue, const struct join_keys *keys, uint64_t user, CBB *commit, CBB *welcome,
                    EVP_HPKE_KEY *next_leaf, struct mls_epoch *next, CBB *next_ctx, CBB *next_tree, uint8_t media[16]) {
 if(!queue->count || queue->count > mls_leaves || prior->epoch == UINT64_MAX) return 0;
 struct mls_tree_node nodes[mls_nodes] = {};
 size_t count, self = mls_nodes, order[mls_leaves];
 if(!parse_tree(prior->tree, nodes, &count)) return 0;
 for(size_t i = 0; i < count; i += 2)
  if(CBS_len(&nodes[i].raw) && nodes[i].id == user) self = i;
 if(self == mls_nodes) return 0;
 for(size_t i = 0; i < queue->count; ++i) { order[i] = i; }
 CBB b[4];
 unsigned n = 0;
 for(; n < 4; ++n)
  if(!CBB_init(&b[n], 256)) break;
 uint8_t tree_hash[32], commit_secret[32] = {};
 EVP_HPKE_KEY_zero(next_leaf);
 int required = 0;
 struct mls_set joins = {};
 struct path_key_set cache = {};
 if(n != 4) goto fail;
 if(!apply_queue(nodes, count, queue, order, (uint32_t)(self / 2), &b[0], tree_hash, &joins, &required)) goto fail;
 CBS prepared;
 CBS_init(&prepared, CBB_data(&b[0]), CBB_len(&b[0]));
 if(required) {
  if(!produce_path(prior, keys, prepared, self, &joins, next_leaf, &cache, &b[1], next_tree, tree_hash, commit_secret)) goto fail;
 } else {
  if(!CBB_add_bytes(next_tree, CBS_data(&prepared), CBS_len(&prepared))) goto fail;
  cache = prior->path;
 }
 CBB *refs = &b[2], *auth = &b[3];
 int ok = 1;
 for(size_t i = 0; i < queue->count && ok; ++i) ok = CBB_add_u8(refs, 2) && CBB_add_u8(refs, 32) && CBB_add_bytes(refs, queue->items[i].reference, 32);
 CBS refs_wire;
 CBS_init(&refs_wire, CBB_data(refs), CBB_len(refs));
 ok = ok && CBB_add_u16(commit, 1) && CBB_add_u16(commit, 1) && CBB_add_u8(commit, 8) && CBB_add_u64(commit, prior->group) && CBB_add_u64(commit, prior->epoch) &&
      CBB_add_u8(commit, 1) && CBB_add_u32(commit, (uint32_t)(self / 2)) && CBB_add_u8(commit, 0) && CBB_add_u8(commit, 3) && append_v(commit, refs_wire) &&
      CBB_add_u8(commit, (uint8_t)required) && CBB_add_bytes(commit, CBB_data(&b[1]), CBB_len(&b[1])) && CBB_add_bytes(auth, CBB_data(commit), CBB_len(commit)) &&
      CBB_add_bytes(auth, CBS_data(&prior->context), CBS_len(&prior->context));
 const size_t sig_offset = CBB_len(commit);
 if(!ok || !labeled_signature(commit, keys->signer, "FramedContentTBS", CBB_data(auth), CBB_len(auth))) goto fail;
 uint8_t confirmed[32], tag[32], mac[32], joiner[32], epoch[32];
 unsigned mac_len;
 SHA256_CTX sha;
 SHA256_Init(&sha);
 SHA256_Update(&sha, prior->interim, 32);
 SHA256_Update(&sha, CBB_data(commit) + 2, CBB_len(commit) - 2);
 SHA256_Final(confirmed, &sha);
 CBS transcript, ctx;
 CBS_init(&transcript, confirmed, 32);
 ok = wire_context(next_ctx, prior->group, prior->epoch + 1, tree_hash, transcript, prior->extensions);
 CBS_init(&ctx, CBB_data(next_ctx), CBB_len(next_ctx));
 ok = ok && commit_keys(prior->init, commit_secret, ctx, joiner, epoch) && confirm_hash(epoch, transcript, tag) && CBB_add_u8(commit, 32) && CBB_add_bytes(commit, tag, 32) &&
      CBB_add_bytes(auth, CBB_data(commit) + sig_offset, CBB_len(commit) - sig_offset) && HMAC(EVP_sha256(), prior->membership, 32, CBB_data(auth), CBB_len(auth), mac, &mac_len) &&
      mac_len == 32 && CBB_add_u8(commit, 32) && CBB_add_bytes(commit, mac, 32) && export_audio(epoch, user, media) && expand(next->init, 32, epoch, "init") &&
      expand(next->membership, 32, epoch, "membership");
 if(ok && welcome) {
  CBS post_tree;
  CBS_init(&post_tree, CBB_data(next_tree), CBB_len(next_tree));
  struct path_key_set welcome_paths = required ? cache : (struct path_key_set){};
  ok = welcome_for_queue(queue, post_tree, ctx, &welcome_paths, self, keys->signer, tag, joiner, welcome);
  OPENSSL_cleanse(&welcome_paths, sizeof(welcome_paths));
 }
 OPENSSL_cleanse(joiner, sizeof(joiner));
 OPENSSL_cleanse(epoch, sizeof(epoch));
 if(!ok) goto fail;
 next->context = ctx;
 CBS_init(&next->tree, CBB_data(next_tree), CBB_len(next_tree));
 next->extensions = prior->extensions;
 next->group = prior->group;
 next->epoch = prior->epoch + 1;
 next->path = cache;
 memcpy(next->confirmed, confirmed, 32);
 interim_hash(transcript, tag, next->interim);
 OPENSSL_cleanse(&cache, sizeof(cache));
 OPENSSL_cleanse(commit_secret, 32);
 while(n) CBB_cleanup(&b[--n]);
 return 1;
fail:
 EVP_HPKE_KEY_cleanup(next_leaf);
 EVP_HPKE_KEY_zero(next_leaf);
 OPENSSL_cleanse(&cache, sizeof(cache));
 OPENSSL_cleanse(commit_secret, 32);
 while(n) CBB_cleanup(&b[--n]);
 return 0;
}
int mls_local_profile(CBS sender, CBB *extensions, uint8_t public_key[65], CBS *stored_sender) {
 CBS key, credential, raw = sender;
 uint16_t type;
 if(!mls_v(&raw, &key) || CBS_len(&key) != 65 || !CBS_get_u16(&raw, &type) || type != 1 || !mls_v(&raw, &credential) || CBS_len(&raw)) return 0;
 CBB ext;
 if(!CBB_init(&ext, 128)) return 0;
 int ok = append_v(&ext, sender) && CBB_add_u16(extensions, 5);
 CBS wrapped;
 CBS_init(&wrapped, CBB_data(&ext), CBB_len(&ext));
 ok = ok && append_v(extensions, wrapped);
 CBB_cleanup(&ext);
 if(ok) {
  memcpy(public_key, CBS_data(&key), 65);
  if(stored_sender) CBS_init(stored_sender, CBB_data(extensions) + CBB_len(extensions) - CBS_len(&sender), CBS_len(&sender));
 }
 return ok;
}
int mls_key_package(CBS package, CBS *leaf, uint8_t reference[32]) {
 CBS input = package;
 uint64_t user;
 return proposal_package(&input, &user, leaf) && !CBS_len(&input) && key_reference(package, reference);
}
int mls_local_group(CBS leaf, CBS extensions, uint64_t group, struct mls_epoch *s, CBB *out_context, CBB *out_tree) {
 const struct mls_tree_node tree[] = {{.raw = leaf}};
 uint8_t root[32], seed[32], joiner[32], epoch[32], confirm[32], zeros[32] = {};
 CBS empty = {}, group_ctx;
 int ok = mls_tree_hash(tree, 0, 0, root) && write_tree(out_tree, tree, 1) && wire_context(out_context, group, 0, root, empty, extensions);
 CBS_init(&group_ctx, CBB_data(out_context), CBB_len(out_context));
 *s = (typeof(*s)){};
 ok = ok && RAND_bytes(seed, 32) && commit_keys(seed, zeros, group_ctx, joiner, epoch) && expand(s->init, 32, epoch, "init") && expand(s->membership, 32, epoch, "membership") &&
      confirm_hash(epoch, empty, confirm);
 if(ok) {
  s->group = group;
  s->context = group_ctx;
  s->extensions = extensions;
  CBS_init(&s->tree, CBB_data(out_tree), CBB_len(out_tree));
  interim_hash(empty, confirm, s->interim);
 }
 OPENSSL_cleanse(seed, sizeof(seed));
 OPENSSL_cleanse(joiner, sizeof(joiner));
 OPENSSL_cleanse(epoch, sizeof(epoch));
 return ok;
}
int mls_queue_matches(CBS wire, const struct mls_epoch *state, const struct dave_proposals *proposals) {
 uint32_t sender;
 CBS refs;
 size_t order[mls_leaves];
 return read_commit_prefix(&wire, state, &sender, &refs) && batch_order(proposals, refs, order);
}
