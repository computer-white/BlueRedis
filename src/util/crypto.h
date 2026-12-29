#pragma once
#include <string>
#include <vector>
#include <cstdint>
#include <cstring>
#include <openssl/sha.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/err.h>

namespace blue
{
    namespace crypto
    {
        using Bytes = std::vector<uint8_t>;

        inline std::string LastError()
        {
            unsigned long e = ERR_get_error();
            if (e == 0)
            {
                return {};
            }
            char buf[256];
            ERR_error_string_n(e, buf, sizeof(buf));
            return buf;
        }

        inline Bytes Digest(const EVP_MD *md, const void *data, size_t len)
        {
            if (!md)
            {
                return {};
            }

            Bytes out(static_cast<size_t>(EVP_MD_size(md)));
            unsigned int outlen{};
            if (EVP_Digest(data, len, out.data(), &outlen, md, nullptr) != 1)
            {
                return {};
            }
            out.resize(outlen);
            return out;
        }

        inline Bytes Sha1(const void *data, size_t len)
        {
            return Digest(EVP_sha1(), data, len);
        }

        inline Bytes Sha256(const void *data, size_t len)
        {
            return Digest(EVP_sha256(), data, len);
        }

        inline Bytes Sha512(const void *data, size_t len)
        {
            return Digest(EVP_sha512(), data, len);
        }

        inline Bytes Md5(const void *data, size_t len)
        {
            return Digest(EVP_md5(), data, len);
        }

        inline std::vector<uint8_t> Sha1(const std::string &s)
        {
            return Sha1(s.data(), s.size());
        }

        inline std::vector<uint8_t> Sha256(const std::string &s)
        {
            return Sha256(s.data(), s.size());
        }

        inline Bytes Sha512(const std::string &s)
        {
            return Sha512(s.data(), s.size());
        }

        inline Bytes Md5(const std::string &s)
        {
            return Md5(s.data(), s.size());
        }

        // 16 进制
        inline std::string ToHex(const Bytes &v)
        {
            static const char *hex = "0123456789abcdef";
            std::string out;
            out.reserve(v.size() * 2);
            for (uint8_t b : v)
            {
                out.push_back(hex[b >> 4]);
                out.push_back(hex[b & 0x0F]);
            }
            return out;
        }

        inline bool FromHex(const std::string &s, Bytes &out)
        {
            if ((s.size() & 1) != 0)
            {
                return false;
            }
            auto nib = [](char c) -> int
            {
                if (c >= '0' && c <= '9')
                {
                    return c - '0';
                }
                if (c >= 'a' && c <= 'f')
                {
                    return c - 'a' + 10;
                }
                if (c >= 'A' && c <= 'F')
                {
                    return c = 'A' + 10;
                }
            };
            out.clear();
            out.reserve(s.size() / 2);
            for (size_t i{}; i < s.size(); i += 2)
            {
                int hi = nib(s[i]), lo = nib(s[i + 1]);
                if (hi < 0 || lo < 0)
                {
                    return false;
                }
                out.push_back(static_cast<uint8_t>((hi << 4) | lo));
            }
            return true;
        }

        // Base64
        inline std::string Base64Encode(const void *data, size_t len)
        {
            if (len == 0)
            {
                return {};
            }
            std::string out(4 * ((len + 2) / 3) + 1, '\0');
            int n = EVP_EncodeBlock(
                reinterpret_cast<unsigned char *>(out.data()),
                static_cast<const unsigned char *>(data),
                static_cast<int>(len));
            if (n < 0)
            {
                return {};
            }
            out.resize(n > 0 ? static_cast<size_t>(n) : 0);
            return out;
        }

        inline std::string Base64Encode(const std::vector<uint8_t> &v)
        {
            return Base64Encode(v.data(), v.size());
        }

        // Base64 解码（用于校验 Sec-WebSocket-Key 是否为合法 16 字节）
        inline bool Base64Decode(const std::string &in, std::vector<uint8_t> &out)
        {
            if (in.empty())
            {
                out.clear();
                return false;
            }
            if ((in.size() & 3) != 0)
            {
                return false;
            }
            out.resize(in.size() / 4 * 3 + 1);
            int n = EVP_DecodeBlock(out.data(),
                                    reinterpret_cast<const unsigned char *>(in.data()),
                                    static_cast<int>(in.size()));
            if (n < 0)
            {
                return false;
            }
            // EVP_DecodeBlock 不处理 '=' 填充，需手动去掉
            size_t pad = 0;
            if (!in.empty() && in[in.size() - 1] == '=')
            {
                ++pad;
            }
            if (in.size() >= 2 && in[in.size() - 2] == '=')
            {
                ++pad;
            }
            if (static_cast<size_t>(n) < pad)
            {
                return false;
            }
            out.resize(static_cast<size_t>(n) - pad);
            return true;
        }

        // HMAC

        inline Bytes Hmac(const EVP_MD *md, const void *key, size_t keyLen,
                          const void *data, size_t dataLen)
        {
            if (!md)
            {
                return {};
            }

            Bytes out(static_cast<size_t>(EVP_MD_size(md)));
            unsigned int outLen{};
            if (HMAC(md, key,
                     static_cast<int>(keyLen),
                     static_cast<const unsigned char *>(data),
                     dataLen, out.data(),
                     &outLen) == nullptr)
            {
                return {};
            }
            out.resize(outLen);
            return out;
        }

        inline Bytes HmacSha1(const void *key, size_t keyLen,
                              const void *data, size_t dataLen)
        {
            return Hmac(EVP_sha1(), key, keyLen, data, dataLen);
        }

        inline Bytes HmacSha256(const void *key, size_t keyLen,
                                const void *data, size_t dataLen)
        {
            return Hmac(EVP_sha256(), key, keyLen, data, dataLen);
        }

        inline Bytes HmacSha1(const std::string &key, const std::string &data)
        {
            return HmacSha1(key.data(), key.size(), data.data(), data.size());
        }

        inline Bytes HmacSha256(const std::string &key, const std::string &data)
        {
            return HmacSha256(key.data(), key.size(), data.data(), data.size());
        }

        // 常量时间比较

        inline bool ConstantTimeEqual(const void *a, const void *b, size_t len)
        {
            return CRYPTO_memcmp(a, b, len) == 0;
        }

        inline bool ConstantTimeEquals(const Bytes &a, const Bytes &b)
        {
            if (a.size() != b.size())
            {
                return false;
            }
            return ConstantTimeEqual(a.data(), b.data(), a.size());
        }

        inline bool ConstantTimeEquals(const std::string &a, const std::string &b)
        {
            if (a.size() != b.size())
            {
                return false;
            }
            return ConstantTimeEqual(a.data(), b.data(), a.size());
        }

        // 随机数

        inline bool RandomBytes(void *out, size_t len)
        {
            return RAND_bytes(static_cast<unsigned char *>(out),
                              static_cast<int>(len)) == 1;
        }

        inline bool RandomBytes(Bytes &out, size_t len)
        {
            out.resize(len);
            return RandomBytes(out.data(), len);
        }

        // 生成 n 字节随机数的 Base64
        inline std::string RandomBase64(size_t nbytes)
        {
            Bytes b;
            if (!RandomBytes(b, nbytes))
            {
                return {};
            }
            return Base64Encode(b);
        }

        // PDKDF2 (口令派生)
        
        inline Bytes pdkdf2HmacSha256(const std::string &password, 
                                    const Bytes &salt,
                                    int iterations,
                                    size_t outLen)
        {
            if (iterations <= 0 || outLen == 0)
            {
                return {};
            }
            Bytes out(outLen);
            unsigned int got{};
            if (PKCS5_PBKDF2_HMAC(password.data(),
                              static_cast<int>(password.size()),
                              salt.data(), static_cast<int>(salt.size()),
                              iterations, EVP_sha256(),
                              static_cast<int>(outLen), out.data()) != 1)
            {
                return {};
            }
            return out;
        }
    }
}
