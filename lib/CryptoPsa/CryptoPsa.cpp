#include "CryptoPsa.h"

#if !CRYPTO_USE_PSA
#include <mbedtls/aes.h>
#include <mbedtls/sha1.h>

#include <cstring>
#endif

namespace crypto {

#if CRYPTO_USE_PSA

namespace {
// psa_crypto_init() is idempotent; every entry point calls it so callers need
// no global setup.
bool initPsa() { return psa_crypto_init() == PSA_SUCCESS; }
}  // namespace

Sha256::Sha256() { ok_ = initPsa() && psa_hash_setup(&op_, PSA_ALG_SHA_256) == PSA_SUCCESS; }

Sha256::~Sha256() { psa_hash_abort(&op_); }

bool Sha256::update(const void* data, size_t len) {
  if (!ok_) return false;
  ok_ = psa_hash_update(&op_, static_cast<const uint8_t*>(data), len) == PSA_SUCCESS;
  return ok_;
}

bool Sha256::finish(uint8_t out[SHA256_SIZE]) {
  if (!ok_) return false;
  size_t written = 0;
  ok_ = psa_hash_finish(&op_, out, SHA256_SIZE, &written) == PSA_SUCCESS && written == SHA256_SIZE;
  return ok_;
}

bool sha256(const void* data, size_t len, uint8_t out[SHA256_SIZE]) {
  if (!initPsa()) return false;
  size_t written = 0;
  return psa_hash_compute(PSA_ALG_SHA_256, static_cast<const uint8_t*>(data), len, out, SHA256_SIZE, &written) ==
             PSA_SUCCESS &&
         written == SHA256_SIZE;
}

bool sha1(const void* data, size_t len, uint8_t out[SHA1_SIZE]) {
  if (!initPsa()) return false;
  size_t written = 0;
  return psa_hash_compute(PSA_ALG_SHA_1, static_cast<const uint8_t*>(data), len, out, SHA1_SIZE, &written) ==
             PSA_SUCCESS &&
         written == SHA1_SIZE;
}

bool aes128CbcDecrypt(const uint8_t key[16], const uint8_t iv[16], const uint8_t* in, size_t len, uint8_t* out) {
  if (len == 0 || len % 16 != 0 || !initPsa()) return false;

  psa_key_attributes_t attrs = PSA_KEY_ATTRIBUTES_INIT;
  psa_set_key_type(&attrs, PSA_KEY_TYPE_AES);
  psa_set_key_bits(&attrs, 128);
  psa_set_key_usage_flags(&attrs, PSA_KEY_USAGE_DECRYPT);
  psa_set_key_algorithm(&attrs, PSA_ALG_CBC_NO_PADDING);
  psa_key_id_t keyId = 0;
  if (psa_import_key(&attrs, key, 16, &keyId) != PSA_SUCCESS) return false;

  psa_cipher_operation_t op = PSA_CIPHER_OPERATION_INIT;
  size_t produced = 0, tail = 0;
  const bool ok = psa_cipher_decrypt_setup(&op, keyId, PSA_ALG_CBC_NO_PADDING) == PSA_SUCCESS &&
                  psa_cipher_set_iv(&op, iv, 16) == PSA_SUCCESS &&
                  psa_cipher_update(&op, in, len, out, len, &produced) == PSA_SUCCESS &&
                  psa_cipher_finish(&op, out + produced, len - produced, &tail) == PSA_SUCCESS &&
                  produced + tail == len;
  psa_cipher_abort(&op);
  psa_destroy_key(keyId);
  return ok;
}

#else  // classic mbedTLS (ESP-IDF 5)

Sha256::Sha256() {
  mbedtls_sha256_init(&ctx_);
  ok_ = mbedtls_sha256_starts(&ctx_, 0) == 0;
}

Sha256::~Sha256() { mbedtls_sha256_free(&ctx_); }

bool Sha256::update(const void* data, size_t len) {
  if (!ok_) return false;
  ok_ = mbedtls_sha256_update(&ctx_, static_cast<const unsigned char*>(data), len) == 0;
  return ok_;
}

bool Sha256::finish(uint8_t out[SHA256_SIZE]) {
  if (!ok_) return false;
  ok_ = mbedtls_sha256_finish(&ctx_, out) == 0;
  return ok_;
}

bool sha256(const void* data, size_t len, uint8_t out[SHA256_SIZE]) {
  return mbedtls_sha256(static_cast<const unsigned char*>(data), len, out, 0) == 0;
}

bool sha1(const void* data, size_t len, uint8_t out[SHA1_SIZE]) {
  return mbedtls_sha1(static_cast<const unsigned char*>(data), len, out) == 0;
}

bool aes128CbcDecrypt(const uint8_t key[16], const uint8_t iv[16], const uint8_t* in, size_t len, uint8_t* out) {
  if (len == 0 || len % 16 != 0) return false;
  mbedtls_aes_context aes;
  mbedtls_aes_init(&aes);
  unsigned char ivCopy[16];
  memcpy(ivCopy, iv, sizeof(ivCopy));  // mbedtls_aes_crypt_cbc advances the IV in place
  const bool ok = mbedtls_aes_setkey_dec(&aes, key, 128) == 0 &&
                  mbedtls_aes_crypt_cbc(&aes, MBEDTLS_AES_DECRYPT, len, ivCopy, in, out) == 0;
  mbedtls_aes_free(&aes);
  return ok;
}

#endif

}  // namespace crypto
