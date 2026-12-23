#include "tapo_cipher.h"

#include <iomanip>
#include <sstream>

#include "tapo_crypto.h"

#ifdef TAPO_USE_PSA
#include <psa/crypto.h>
#else
#include <mbedtls/aes.h>
#include <mbedtls/md.h>
#endif

namespace esphome {
namespace tapo {

// AES-128-CBC without padding. `in` must be a multiple of 16 bytes and `iv`
// exactly 16 bytes. Returns false on error.
#ifdef TAPO_USE_PSA
static bool aes_cbc(bool encrypt, const std::vector<uint8_t> &key, const std::vector<uint8_t> &iv,
                    const std::vector<uint8_t> &in, std::vector<uint8_t> &out) {
  if (psa_crypto_init() != PSA_SUCCESS) {
    return false;
  }

  psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
  psa_set_key_type(&attributes, PSA_KEY_TYPE_AES);
  psa_set_key_bits(&attributes, key.size() * 8);
  psa_set_key_usage_flags(&attributes, encrypt ? PSA_KEY_USAGE_ENCRYPT : PSA_KEY_USAGE_DECRYPT);
  psa_set_key_algorithm(&attributes, PSA_ALG_CBC_NO_PADDING);

  psa_key_id_t key_id = 0;
  if (psa_import_key(&attributes, key.data(), key.size(), &key_id) != PSA_SUCCESS) {
    return false;
  }

  out.resize(in.size());
  size_t written = 0;
  size_t finished = 0;
  psa_cipher_operation_t op = PSA_CIPHER_OPERATION_INIT;
  psa_status_t status = encrypt ? psa_cipher_encrypt_setup(&op, key_id, PSA_ALG_CBC_NO_PADDING)
                                : psa_cipher_decrypt_setup(&op, key_id, PSA_ALG_CBC_NO_PADDING);
  if (status == PSA_SUCCESS) {
    status = psa_cipher_set_iv(&op, iv.data(), iv.size());
  }
  if (status == PSA_SUCCESS) {
    status = psa_cipher_update(&op, in.data(), in.size(), out.data(), out.size(), &written);
  }
  if (status == PSA_SUCCESS) {
    status = psa_cipher_finish(&op, out.data() + written, out.size() - written, &finished);
  }
  psa_cipher_abort(&op);
  psa_destroy_key(key_id);
  return status == PSA_SUCCESS && written + finished == in.size();
}
#else
static bool aes_cbc(bool encrypt, const std::vector<uint8_t> &key, std::vector<uint8_t> iv,
                    const std::vector<uint8_t> &in, std::vector<uint8_t> &out) {
  out.resize(in.size());
  mbedtls_aes_context ctx;
  mbedtls_aes_init(&ctx);
  int rc = encrypt ? mbedtls_aes_setkey_enc(&ctx, key.data(), key.size() * 8)
                   : mbedtls_aes_setkey_dec(&ctx, key.data(), key.size() * 8);
  if (rc == 0) {
    rc = mbedtls_aes_crypt_cbc(&ctx, encrypt ? MBEDTLS_AES_ENCRYPT : MBEDTLS_AES_DECRYPT, in.size(), iv.data(),
                               in.data(), out.data());
  }
  mbedtls_aes_free(&ctx);
  return rc == 0;
}
#endif

TapoCipher::TapoCipher(const std::vector<uint8_t> &local_seed, const std::vector<uint8_t> &remote_seed,
                       const std::vector<uint8_t> &auth_hash) {
  auto local_hash = TapoCipher::concat(TapoCipher::concat(local_seed, remote_seed), auth_hash);
  this->key_ = this->key_derive(local_hash);
  auto iv_seq_pair = this->iv_derive(local_hash);
  this->iv_ = iv_seq_pair.first;
  this->seq_ = iv_seq_pair.second;
  this->sig_ = this->sig_derive(local_hash);
}

TapoCipher::EncryptedMessage TapoCipher::encrypt(const std::string &data) {
  this->seq_ += 1;
  auto iv_seq_data = this->iv_seq(this->seq_);

  std::vector<uint8_t> encrypted_data;
  if (!aes_cbc(true, this->key_, iv_seq_data, this->pad(data), encrypted_data)) {
    return {{}, this->seq_};
  }

  auto seq_bytes = TapoCipher::to_bytes(this->seq_);
  auto combined = TapoCipher::concat(TapoCipher::concat(this->sig_, seq_bytes), encrypted_data);
  auto signature = TapoCipher::sha256(combined);

  EncryptedMessage result;
  result.body = TapoCipher::concat(signature, encrypted_data);
  result.seq = this->seq_;
  return result;
}

bool TapoCipher::decrypt(uint32_t seq, const std::vector<uint8_t> &cipher_data, std::string &out) {
  if (cipher_data.size() < 32) {
    return false;
  }

  std::vector<uint8_t> encrypted_data(cipher_data.begin() + 32, cipher_data.end());
  if (encrypted_data.empty() || (encrypted_data.size() % 16) != 0) {
    return false;
  }

  auto iv_seq_data = this->iv_seq(seq);

  std::vector<uint8_t> decrypted_data;
  if (!aes_cbc(false, this->key_, iv_seq_data, encrypted_data, decrypted_data)) {
    return false;
  }

  return this->unpad(decrypted_data, out);
}

#ifdef TAPO_USE_PSA
static std::vector<uint8_t> digest(psa_algorithm_t alg, const std::vector<uint8_t> &data) {
  // Left zero-filled on error so callers can still slice it safely.
  std::vector<uint8_t> hash(PSA_HASH_LENGTH(alg));
  size_t len = 0;
  if (psa_crypto_init() == PSA_SUCCESS) {
    psa_hash_compute(alg, data.data(), data.size(), hash.data(), hash.size(), &len);
  }
  return hash;
}

std::vector<uint8_t> TapoCipher::sha1(const std::vector<uint8_t> &data) { return digest(PSA_ALG_SHA_1, data); }

std::vector<uint8_t> TapoCipher::sha256(const std::vector<uint8_t> &data) { return digest(PSA_ALG_SHA_256, data); }
#else
static std::vector<uint8_t> digest(mbedtls_md_type_t type, const std::vector<uint8_t> &data) {
  const mbedtls_md_info_t *info = mbedtls_md_info_from_type(type);
  if (info == nullptr) {
    return {};
  }
  std::vector<uint8_t> hash(mbedtls_md_get_size(info));
  mbedtls_md(info, data.data(), data.size(), hash.data());
  return hash;
}

std::vector<uint8_t> TapoCipher::sha1(const std::vector<uint8_t> &data) {
  return digest(MBEDTLS_MD_SHA1, data);
}

std::vector<uint8_t> TapoCipher::sha256(const std::vector<uint8_t> &data) {
  return digest(MBEDTLS_MD_SHA256, data);
}
#endif

std::vector<uint8_t> TapoCipher::concat(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b) {
  std::vector<uint8_t> combined(a);
  combined.insert(combined.end(), b.begin(), b.end());
  return combined;
}

std::vector<uint8_t> TapoCipher::concat(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b,
                                        const std::vector<uint8_t> &c) {
  std::vector<uint8_t> combined(a);
  combined.insert(combined.end(), b.begin(), b.end());
  combined.insert(combined.end(), c.begin(), c.end());
  return combined;
}

std::string TapoCipher::to_hex_string(const std::vector<uint8_t> &data) {
  std::ostringstream oss;
  for (uint8_t byte : data) {
    oss << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(byte);
  }
  return oss.str();
}

std::vector<uint8_t> TapoCipher::key_derive(const std::vector<uint8_t> &local_hash) {
  auto input = TapoCipher::concat({'l', 's', 'k'}, local_hash);
  auto hash = TapoCipher::sha256(input);
  return std::vector<uint8_t>(hash.begin(), hash.begin() + 16);
}

std::pair<std::vector<uint8_t>, uint32_t> TapoCipher::iv_derive(const std::vector<uint8_t> &local_hash) {
  auto input = TapoCipher::concat({'i', 'v'}, local_hash);
  auto hash = TapoCipher::sha256(input);
  std::vector<uint8_t> iv(hash.begin(), hash.begin() + 12);
  uint32_t seq = (static_cast<uint32_t>(hash[28]) << 24) | (static_cast<uint32_t>(hash[29]) << 16) |
                 (static_cast<uint32_t>(hash[30]) << 8) | (static_cast<uint32_t>(hash[31]));
  return {iv, seq};
}

std::vector<uint8_t> TapoCipher::sig_derive(const std::vector<uint8_t> &local_hash) {
  auto input = TapoCipher::concat({'l', 'd', 'k'}, local_hash);
  auto hash = TapoCipher::sha256(input);
  return std::vector<uint8_t>(hash.begin(), hash.begin() + 28);
}

std::vector<uint8_t> TapoCipher::iv_seq(uint32_t seq) {
  auto seq_bytes = TapoCipher::to_bytes(seq);
  return TapoCipher::concat(this->iv_, seq_bytes);
}

std::vector<uint8_t> TapoCipher::pad(const std::string &data) {
  size_t padding_len = 16 - (data.size() % 16);
  std::vector<uint8_t> padded(data.begin(), data.end());
  padded.insert(padded.end(), padding_len, static_cast<uint8_t>(padding_len));
  return padded;
}

bool TapoCipher::unpad(const std::vector<uint8_t> &data, std::string &out) {
  if (data.empty()) {
    return false;
  }

  uint8_t padding_len = data.back();
  if (padding_len == 0 || padding_len > 16 || padding_len > data.size()) {
    return false;
  }

  for (size_t i = data.size() - padding_len; i < data.size(); i++) {
    if (data[i] != padding_len) {
      return false;
    }
  }

  out.assign(data.begin(), data.end() - padding_len);
  return true;
}

std::vector<uint8_t> TapoCipher::to_bytes(uint32_t value) {
  return {static_cast<uint8_t>(value >> 24), static_cast<uint8_t>(value >> 16), static_cast<uint8_t>(value >> 8),
          static_cast<uint8_t>(value)};
}

}  // namespace tapo
}  // namespace esphome
