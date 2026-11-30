#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <esp_system.h>
#include <mbedtls/gcm.h>
#include <mbedtls/md.h>
#include <vector>

namespace pairingCrypto {
inline int nibble(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    return -1;
}

inline bool decode(const char *value, size_t length, uint8_t *out)
{
    if (!value || strlen(value) != length * 2) return false;
    for (size_t i = 0; i < length; ++i)
    {
        const int hi = nibble(value[2 * i]);
        const int lo = nibble(value[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return true;
}

inline String encode(const uint8_t *value, size_t length)
{
    static const char digits[] = "0123456789abcdef";
    String out;
    if (!out.reserve(length * 2)) return out;
    for (size_t i = 0; i < length; ++i)
    {
        out += digits[value[i] >> 4];
        out += digits[value[i] & 15];
    }
    return out;
}

inline String sign(const uint8_t key[32], const String &message)
{
    uint8_t result[32];
    const auto *info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (!info || mbedtls_md_hmac(info, key, 32,
        reinterpret_cast<const uint8_t *>(message.c_str()), message.length(), result) != 0) return "";
    return encode(result, sizeof(result));
}

inline bool verify(const uint8_t key[32], const String &message, const char *proof)
{
    const String expected = sign(key, message);
    if (expected.length() != 64 || !proof || strlen(proof) != 64) return false;
    volatile unsigned diff = 0;
    for (size_t i = 0; i < 64; ++i) diff |= expected[i] ^ proof[i];
    return diff == 0;
}

inline bool decrypt(const uint8_t key[32], JsonObjectConst envelope, size_t limit, JsonDocument &out)
{
    const char *hex = envelope["ciphertext"] | "";
    const size_t length = strlen(hex);
    uint8_t iv[12], tag[16];
    if (!length || length % 2 || length / 2 > limit ||
        !decode(envelope["iv"] | "", sizeof(iv), iv) || !decode(envelope["tag"] | "", sizeof(tag), tag)) return false;
    std::vector<uint8_t> ciphertext(length / 2), plaintext(length / 2);
    if (!decode(hex, ciphertext.size(), ciphertext.data())) return false;
    mbedtls_gcm_context context;
    mbedtls_gcm_init(&context);
    bool ok = mbedtls_gcm_setkey(&context, MBEDTLS_CIPHER_ID_AES, key, 256) == 0 &&
        mbedtls_gcm_auth_decrypt(&context, ciphertext.size(), iv, sizeof(iv), nullptr, 0,
            tag, sizeof(tag), ciphertext.data(), plaintext.data()) == 0;
    mbedtls_gcm_free(&context);
    return ok && !deserializeJson(out, static_cast<const uint8_t *>(plaintext.data()), plaintext.size(),
                                  DeserializationOption::NestingLimit(3)) && out.is<JsonObject>();
}

inline bool encrypt(const uint8_t key[32], const String &payload, JsonObject envelope)
{
    uint8_t iv[12], tag[16];
    esp_fill_random(iv, sizeof(iv));
    std::vector<uint8_t> ciphertext(payload.length());
    mbedtls_gcm_context context;
    mbedtls_gcm_init(&context);
    bool ok = mbedtls_gcm_setkey(&context, MBEDTLS_CIPHER_ID_AES, key, 256) == 0 &&
        mbedtls_gcm_crypt_and_tag(&context, MBEDTLS_GCM_ENCRYPT, payload.length(), iv, sizeof(iv), nullptr, 0,
            reinterpret_cast<const uint8_t *>(payload.c_str()), ciphertext.data(), sizeof(tag), tag) == 0;
    mbedtls_gcm_free(&context);
    if (!ok) return false;
    envelope["iv"] = encode(iv, sizeof(iv));
    envelope["ciphertext"] = encode(ciphertext.data(), ciphertext.size());
    envelope["tag"] = encode(tag, sizeof(tag));
    return envelope["iv"].as<String>().length() == sizeof(iv) * 2 &&
        envelope["ciphertext"].as<String>().length() == payload.length() * 2 &&
        envelope["tag"].as<String>().length() == sizeof(tag) * 2;
}
}
