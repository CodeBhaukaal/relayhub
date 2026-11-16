// X25519 + HKDF-SHA256 + AES-256-GCM, compatible with backend/crypto.go
#pragma once
#include <Arduino.h>
#include "mbedtls/ecp.h"
#include "mbedtls/ecdh.h"
#include "mbedtls/gcm.h"
#include "mbedtls/md.h"
#include "mbedtls/base64.h"
#include <esp_random.h>

static int sb_rng(void*, unsigned char* out, size_t len) { esp_fill_random(out, len); return 0; }

static void sb_clamp(uint8_t k[32]) { k[0] &= 248; k[31] &= 127; k[31] |= 64; }

// out = scalar * point (both little-endian 32 bytes, RFC 7748)
static bool sb_x25519(const uint8_t priv[32], const uint8_t point[32], uint8_t out[32]) {
  uint8_t k[32]; memcpy(k, priv, 32); sb_clamp(k);
  mbedtls_ecp_group g; mbedtls_ecp_point P, R; mbedtls_mpi d;
  mbedtls_ecp_group_init(&g); mbedtls_ecp_point_init(&P); mbedtls_ecp_point_init(&R); mbedtls_mpi_init(&d);
  bool ok = mbedtls_ecp_group_load(&g, MBEDTLS_ECP_DP_CURVE25519) == 0 &&
            mbedtls_mpi_read_binary_le(&d, k, 32) == 0 &&
            mbedtls_ecp_point_read_binary(&g, &P, point, 32) == 0 &&
            mbedtls_ecp_mul(&g, &R, &d, &P, sb_rng, nullptr) == 0;
  size_t olen = 0;
  if (ok) ok = mbedtls_ecp_point_write_binary(&g, &R, MBEDTLS_ECP_PF_UNCOMPRESSED, &olen, out, 32) == 0 && olen == 32;
  mbedtls_ecp_group_free(&g); mbedtls_ecp_point_free(&P); mbedtls_ecp_point_free(&R); mbedtls_mpi_free(&d);
  memset(k, 0, 32);
  return ok;
}

static void sb_x25519_public(const uint8_t priv[32], uint8_t pub[32]) {
  uint8_t base[32] = {9};
  sb_x25519(priv, base, pub);
}

static String sb_b64encode(const uint8_t* b, size_t n) {
  size_t olen = 0; unsigned char out[256];
  mbedtls_base64_encode(out, sizeof out, &olen, b, n);
  return String((char*)out).substring(0, olen);
}

static int sb_b64decode(const char* s, uint8_t* out, size_t cap) {
  size_t olen = 0;
  if (mbedtls_base64_decode(out, cap, &olen, (const unsigned char*)s, strlen(s)) != 0) return -1;
  return (int)olen;
}

static void sb_hmac(const uint8_t* key, size_t klen, const uint8_t* msg, size_t mlen, uint8_t out[32]) {
  mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, klen, msg, mlen, out);
}

// HKDF-SHA256 producing 32 bytes
static void sb_hkdf32(const uint8_t* ikm, size_t ilen, const uint8_t* salt, size_t slen, const char* info, uint8_t out[32]) {
  uint8_t prk[32]; sb_hmac(salt, slen, ikm, ilen, prk);
  uint8_t buf[64]; size_t il = strlen(info); memcpy(buf, info, il); buf[il] = 1;
  sb_hmac(prk, 32, buf, il + 1, out);
  memset(prk, 0, 32);
}

// Opens a payload sealed by the backend. Returns plaintext in `out`.
static bool sb_open(const uint8_t priv[32], const String& opId, const String& aad, const char* epkB64, const char* nonceB64, const char* ctB64, String& out) {
  uint8_t epk[48], nonce[24], ct[400], shared[32], key[32], pt[400];
  if (sb_b64decode(epkB64, epk, sizeof epk) != 32) return false;
  if (sb_b64decode(nonceB64, nonce, sizeof nonce) != 12) return false;
  int clen = sb_b64decode(ctB64, ct, sizeof ct);
  if (clen < 17) return false;
  if (!sb_x25519(priv, epk, shared)) return false;
  sb_hkdf32(shared, 32, (const uint8_t*)opId.c_str(), opId.length(), "relayhub-wifi-v1", key);
  memset(shared, 0, 32);
  mbedtls_gcm_context g; mbedtls_gcm_init(&g);
  bool ok = mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, key, 256) == 0 &&
            mbedtls_gcm_auth_decrypt(&g, clen - 16, nonce, 12, (const uint8_t*)aad.c_str(), aad.length(), ct + clen - 16, 16, ct, pt) == 0;
  mbedtls_gcm_free(&g); memset(key, 0, 32);
  if (ok) { pt[clen - 16] = 0; out = String((char*)pt); }
  memset(pt, 0, sizeof pt);
  return ok;
}
