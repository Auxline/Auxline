// SPDX-License-Identifier: Apache-2.0
#include <openssl/bytestring.h>
#include <openssl/digest.h>
#include <openssl/ec_key.h>
#include <openssl/evp.h>
#include <openssl/hpke.h>
#include <openssl/mem.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "key-package.h"
static int varint(CBB *out, size_t n) {
 if(n < 64) return CBB_add_u8(out, (uint8_t)n);
 if(n < 16384) return CBB_add_u16(out, (uint16_t)(n | 0x4000));
 if(n < (1UL << 30)) return CBB_add_u32(out, (uint32_t)(n | 0x80000000));
 return 0;
}
static int vector(CBB *out, const uint8_t *bytes, size_t n) { return varint(out, n) && (!n || CBB_add_bytes(out, bytes, n)); }
static int vector2(CBB *out, uint16_t v) { return CBB_add_u8(out, 2) && CBB_add_u16(out, v); }
int labeled_signature(CBB *out, EVP_PKEY *key, const char *label, const uint8_t *bytes, size_t n) {
 CBB input;
 if(!CBB_init(&input, n + 48)) return 0;
 EVP_MD_CTX *md = EVP_MD_CTX_new();
 uint8_t sig[80];
 size_t sig_n = sizeof(sig);
 const size_t len = strlen(label);
 const int ok = md && varint(&input, 8 + len) && CBB_add_bytes(&input, (const uint8_t *)"MLS 1.0 ", 8) && CBB_add_bytes(&input, (const uint8_t *)label, len) &&
                vector(&input, bytes, n) && EVP_DigestSignInit(md, 0, EVP_sha256(), 0, key) && EVP_DigestSign(md, sig, &sig_n, CBB_data(&input), CBB_len(&input)) &&
                vector(out, sig, sig_n);
 EVP_MD_CTX_free(md);
 CBB_cleanup(&input);
 return ok;
}
int key_package(CBB *out, struct join_keys *keys, uint64_t user) {
 EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_EC, 0);
 int ok = ctx && EVP_PKEY_keygen_init(ctx) && EVP_PKEY_CTX_set_ec_paramgen_curve_nid(ctx, NID_X9_62_prime256v1) && EVP_PKEY_keygen(ctx, &keys->signer);
 EVP_PKEY_CTX_free(ctx);
 if(!ok || !EVP_HPKE_KEY_generate(&keys->init, EVP_hpke_p256_hkdf_sha256()) || !EVP_HPKE_KEY_generate(&keys->leaf, EVP_hpke_p256_hkdf_sha256())) return 0;
 uint8_t pub_init[65], pub_leaf[65];
 size_t init_n, leaf_n;
 if(!EVP_HPKE_KEY_public_key(&keys->init, pub_init, &init_n, sizeof(pub_init)) || !EVP_HPKE_KEY_public_key(&keys->leaf, pub_leaf, &leaf_n, sizeof(pub_leaf))) return 0;
 const EC_KEY *ec = EVP_PKEY_get0_EC_KEY(keys->signer);
 uint8_t pub_sign[65];
 size_t sign_n = EC_POINT_point2oct(EC_KEY_get0_group(ec), EC_KEY_get0_public_key(ec), POINT_CONVERSION_UNCOMPRESSED, pub_sign, sizeof(pub_sign), 0);
 if(!sign_n || !CBB_add_u16(out, 1) || !CBB_add_u16(out, 2) || !vector(out, pub_init, init_n)) return 0;
 const size_t leaf_start = CBB_len(out);
 if(!vector(out, pub_leaf, leaf_n) || !vector(out, pub_sign, sign_n) || !CBB_add_u16(out, 1) || !CBB_add_u8(out, 8) || !CBB_add_u64(out, user) || !vector2(out, 1) ||
    !vector2(out, 2) || !CBB_add_u8(out, 0) || !CBB_add_u8(out, 0) || !vector2(out, 1) || !CBB_add_u8(out, 1) || !CBB_add_u64(out, 0) || !CBB_add_u64(out, UINT64_MAX) ||
    !CBB_add_u8(out, 0))
  return 0;
 return labeled_signature(out, keys->signer, "LeafNodeTBS", CBB_data(out) + leaf_start, CBB_len(out) - leaf_start) && CBB_add_u8(out, 0) &&
        labeled_signature(out, keys->signer, "KeyPackageTBS", CBB_data(out), CBB_len(out));
}
void join_keys_cleanup(struct join_keys *keys) {
 EVP_PKEY_free(keys->signer);
 EVP_HPKE_KEY_cleanup(&keys->leaf);
 EVP_HPKE_KEY_cleanup(&keys->init);
}
