#pragma once
#include "auth.hpp"
#include <algorithm>
#include <memory>
#include <cstring>
#if !defined(__ANDROID__) && !defined(__APPLE__) && !defined(_WIN32)
#include <openssl/core_names.h>
#include <openssl/err.h>
#endif

namespace shatter::link {
// Adapter ABI. Generate returns an uncompressed P-256 public point followed
// by a platform-private key encoding. Only the first 65 bytes go on the wire.
// Seal/open use a 12-byte nonce and a 16-byte trailing AES-256-GCM tag.
enum class Operation { generate, agree, seal, open };
#ifdef __APPLE__
extern "C" int shatter_crypto(int, const char*, int, const char*, int, const char*, int, char*, int);
#elif defined(__ANDROID__)
inline jmethodID crypt_method;
#elif defined(_WIN32)
#include "windows/crypto.hpp"
#endif

inline std::string crypto(Operation op, const std::string& key = {}, const std::string& iv = {},
                          const std::string& input = {})
{
    const bool seal = op == Operation::seal;
    if (op == Operation::agree && (input.size()!=65 || input[0]!=4)) return {};
    if ((seal || op == Operation::open) && (iv.size()!=12 || key.size()!=32 ||
        (!seal && input.size()<16))) return {};
#if defined(__APPLE__)
    std::string output(2048,0);
    int size = shatter_crypto(int(op),key.data(),int(key.size()),iv.data(),int(iv.size()),
                              input.data(),int(input.size()),output.data(),int(output.size()));
    if (size <= 0) return {};
    output.resize(size);
    return output;
#elif defined(__ANDROID__)
    thread_local Attachment attachment;
    auto* env = attachment.env;
    if (env->PushLocalFrame(4)) throw std::runtime_error("No JNI memory");
    auto array = [env](const std::string& value) {
        auto a = env->NewByteArray(value.size());
        if (a) env->SetByteArrayRegion(a,0,value.size(),reinterpret_cast<const jbyte*>(value.data()));
        return a;
    };
    auto k = array(key), v = array(iv), d = array(input);
    auto result = k && v && d ? static_cast<jbyteArray>(env->CallStaticObjectMethod(
        service, crypt_method, jint(op), k, v, d)) : nullptr;
    std::string output;
    if (result && !env->ExceptionCheck()) {
        output.resize(env->GetArrayLength(result));
        env->GetByteArrayRegion(result,0,output.size(),reinterpret_cast<jbyte*>(output.data()));
    }
    if (env->ExceptionCheck()) { env->ExceptionClear(); output.clear(); }
    env->PopLocalFrame(nullptr);
    return output;
#elif defined(_WIN32)
    return windows_crypto(op,key,iv,input);
#else
    using Key = std::unique_ptr<EVP_PKEY,decltype(&EVP_PKEY_free)>;
    using Context = std::unique_ptr<EVP_PKEY_CTX,decltype(&EVP_PKEY_CTX_free)>;
    auto bytes = [](const std::string& s) { return reinterpret_cast<const unsigned char*>(s.data()); };
    if (op == Operation::generate) {
        Key k(EVP_PKEY_Q_keygen(nullptr,nullptr,"EC","prime256v1"),EVP_PKEY_free);
        if (!k) return {};
        int n = i2d_PrivateKey(k.get(),nullptr);
        if (n<=0) return {};
        std::string output(65+n,0);
        auto* p = reinterpret_cast<unsigned char*>(output.data());
        size_t len = 0;
        if (!EVP_PKEY_get_octet_string_param(k.get(),OSSL_PKEY_PARAM_PUB_KEY,p,65,&len) || len!=65) return {};
        p += 65;
        return i2d_PrivateKey(k.get(),&p)==n ? output : "";
    }
    if (op == Operation::agree) {
        auto p = bytes(key);
        Key local(d2i_AutoPrivateKey(nullptr,&p,long(key.size())),EVP_PKEY_free);
        Context import(EVP_PKEY_CTX_new_from_name(nullptr,"EC",nullptr),EVP_PKEY_CTX_free);
        char group[] = "prime256v1";
        OSSL_PARAM params[] = {
            OSSL_PARAM_construct_utf8_string(OSSL_PKEY_PARAM_GROUP_NAME,group,0),
            OSSL_PARAM_construct_octet_string(OSSL_PKEY_PARAM_PUB_KEY,const_cast<char*>(input.data()),input.size()),
            OSSL_PARAM_construct_end()
        };
        EVP_PKEY* raw = nullptr;
        if (!local || !import || EVP_PKEY_fromdata_init(import.get())<=0 ||
            EVP_PKEY_fromdata(import.get(),&raw,EVP_PKEY_PUBLIC_KEY,params)<=0) { ERR_clear_error(); return {}; }
        Key remote(raw,EVP_PKEY_free);
        Context ctx(EVP_PKEY_CTX_new(local.get(),nullptr),EVP_PKEY_CTX_free);
        std::string result(32,0);
        size_t n = result.size();
        if (!ctx || EVP_PKEY_derive_init(ctx.get())<=0 || EVP_PKEY_derive_set_peer(ctx.get(),remote.get())<=0 ||
            EVP_PKEY_derive(ctx.get(),reinterpret_cast<unsigned char*>(result.data()),&n)<=0 || n!=32) {
            ERR_clear_error();
            return {};
        }
        return result;
    }
    std::unique_ptr<EVP_CIPHER_CTX,decltype(&EVP_CIPHER_CTX_free)> ctx(EVP_CIPHER_CTX_new(),EVP_CIPHER_CTX_free);
    auto* c = ctx.get();
    int n = 0, tail = 0;
    int len = int(input.size()) - (seal ? 0 : 16);
    std::string output(len+16,0);
    auto* dst = reinterpret_cast<unsigned char*>(output.data());
    if (!c || EVP_CipherInit_ex(c,EVP_aes_256_gcm(),nullptr,bytes(key),bytes(iv),seal)!=1 ||
        (!seal && EVP_CIPHER_CTX_ctrl(c,EVP_CTRL_GCM_SET_TAG,16,const_cast<char*>(input.data()+len))!=1) ||
        EVP_CipherUpdate(c,dst,&n,bytes(input),len)!=1 || EVP_CipherFinal_ex(c,dst+n,&tail)!=1 ||
        n+tail!=len || (seal && EVP_CIPHER_CTX_ctrl(c,EVP_CTRL_GCM_GET_TAG,16,dst+len)!=1)) return {};
    output.resize(len+(seal ? 16 : 0));
    return output;
#endif
}
} // namespace shatter::link
