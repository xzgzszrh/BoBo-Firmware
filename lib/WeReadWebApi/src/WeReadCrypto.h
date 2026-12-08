#pragma once

#include <cstddef>
#include <cstdint>

namespace WeReadCrypto {

// Decrypts the Base64-encoded `encryptKey` received from `/book/chapterdownload`
// HTTP response header using the user's `vid` via AES-128-CBC.
// Resulting null-terminated string is the ZipCrypto password.
bool decryptEncryptKey(const char* encryptKeyBase64, const char* vid, char* outPassword, size_t outPasswordSize);

// PKWare Traditional ZipCrypto stream decryptor
class ZipCryptoStream {
 public:
  ZipCryptoStream() = default;
  explicit ZipCryptoStream(const char* password) { init(password); }

  void init(const char* password);
  uint8_t decryptByte(uint8_t cipher);
  void decryptBuffer(const uint8_t* in, uint8_t* out, size_t len);

 private:
  uint32_t key0_ = 0x12345678;
  uint32_t key1_ = 0x23456789;
  uint32_t key2_ = 0x34567890;

  void updateKeys(uint8_t b);
};

}  // namespace WeReadCrypto
