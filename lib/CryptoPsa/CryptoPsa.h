#pragma once

// SHA-256, SHA-1 and AES-128-CBC behind one small API. ESP-IDF 6 ships mbedTLS 4,
// which no longer exposes the mbedtls_sha256_* / mbedtls_aes_* contexts, so it
// goes through the PSA Crypto API; the ESP-IDF 5 targets (ESP32-S3) keep the
// classic mbedTLS contexts.

#include <esp_idf_version.h>

#include <cstddef>
#include <cstdint>

#if ESP_IDF_VERSION_MAJOR >= 6
#define CRYPTO_USE_PSA 1
#include <psa/crypto.h>
#else
#define CRYPTO_USE_PSA 0
#include <mbedtls/sha256.h>
#endif

namespace crypto {

constexpr size_t SHA256_SIZE = 32;

// Incremental SHA-256. A failed setup or update makes finish() return false.
class Sha256 {
 public:
  Sha256();
  ~Sha256();
  Sha256(const Sha256&) = delete;
  Sha256& operator=(const Sha256&) = delete;

  bool update(const void* data, size_t len);
  bool finish(uint8_t out[SHA256_SIZE]);

 private:
#if CRYPTO_USE_PSA
  psa_hash_operation_t op_ = PSA_HASH_OPERATION_INIT;
#else
  mbedtls_sha256_context ctx_;
#endif
  bool ok_ = false;
};

bool sha256(const void* data, size_t len, uint8_t out[SHA256_SIZE]);

constexpr size_t SHA1_SIZE = 20;

// SHA-1, only for protocols that mandate it (WebSocket accept keys).
bool sha1(const void* data, size_t len, uint8_t out[SHA1_SIZE]);

// Raw AES-128-CBC decryption (no padding removal); len must be a multiple of 16.
bool aes128CbcDecrypt(const uint8_t key[16], const uint8_t iv[16], const uint8_t* in, size_t len, uint8_t* out);

}  // namespace crypto
