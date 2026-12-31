#pragma once
#include <array>
#include <stdexcept>
#include <string>
#ifdef __ANDROID__
#include <jni.h>
#elif defined(__APPLE__)
#include <CommonCrypto/CommonHMAC.h>
#elif defined(_WIN32)
#include <windows.h>
#include <bcrypt.h>
#else
#include <openssl/hmac.h>
#include <openssl/rand.h>
#endif

namespace shatter::link {
#ifdef __ANDROID__
inline JavaVM* vm;
inline jclass service;
inline jmethodID authenticate;
struct Attachment {
    JNIEnv* env = nullptr;
    bool attached = false;
    Attachment() {
        if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
            if (vm->AttachCurrentThread(&env, nullptr)) throw std::runtime_error("Cannot attach link worker");
            attached = true;
        }
    }
    ~Attachment() { if (attached) vm->DetachCurrentThread(); }
};
#endif

inline std::string tag(const std::string& key, const std::string& data)
{
    std::string out(32, '\0');
    auto* bytes = reinterpret_cast<unsigned char*>(out.data());
#ifdef __ANDROID__
    thread_local Attachment worker;
    auto* env = worker.env;
    if (env->PushLocalFrame(4)) throw std::runtime_error("No JNI memory");
    auto array = [env](const std::string& value) {
        auto a = env->NewByteArray(value.size());
        if (a) env->SetByteArrayRegion(a, 0, value.size(), reinterpret_cast<const jbyte*>(value.data()));
        return a;
    };
    auto k = array(key), d = array(data);
    auto result = k && d ? static_cast<jbyteArray>(env->CallStaticObjectMethod(service, authenticate, k, d)) : nullptr;
    if (result) env->GetByteArrayRegion(result, 0, 32, reinterpret_cast<jbyte*>(bytes));
    bool failed = !result || env->ExceptionCheck();
    if (failed) env->ExceptionClear();
    env->PopLocalFrame(nullptr);
    if (failed) throw std::runtime_error("Android HMAC failed");
#elif defined(__APPLE__)
    CCHmac(kCCHmacAlgSHA256, key.data(), key.size(), data.data(), data.size(), bytes);
#elif defined(_WIN32)
    auto ptr = [](const std::string& v) { return reinterpret_cast<PUCHAR>(const_cast<char*>(v.data())); };
    if (BCryptHash(BCRYPT_HMAC_SHA256_ALG_HANDLE, ptr(key), ULONG(key.size()), ptr(data),
                   ULONG(data.size()), bytes, 32) < 0) throw std::runtime_error("Windows HMAC failed");
#else
    if (!HMAC(EVP_sha256(), key.data(), int(key.size()), reinterpret_cast<const unsigned char*>(data.data()),
              data.size(), bytes, nullptr)) throw std::runtime_error("HMAC failed");
#endif
    return out;
}

inline unsigned random_word()
{
    unsigned n;
#ifdef _WIN32
    if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&n), sizeof n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        throw std::runtime_error("Windows RNG failed");
#elif defined(__APPLE__) || defined(__ANDROID__)
    arc4random_buf(&n, sizeof n);
#else
    if (RAND_bytes(reinterpret_cast<unsigned char*>(&n), sizeof n) != 1) throw std::runtime_error("RNG failed");
#endif
    return n;
}

inline std::string nonce()
{
    std::string id;
    for (int i = 0; i < 4; ++i) {
        unsigned n = random_word();
        for (int j = 0; j < 8; ++j, n >>= 4) id += "0123456789abcdef"[n & 15];
    }
    return id;
}

inline std::string pairing_code()
{
    unsigned n;
    do { n = random_word(); } while (n >= 4200000000u);
    return std::to_string(100000000u + n % 100000000u).substr(1);
}
} // namespace shatter::link
