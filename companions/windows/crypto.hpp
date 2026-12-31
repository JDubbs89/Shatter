#pragma once
// Included in shatter::link by crypto.hpp.
struct CngKey {
    BCRYPT_KEY_HANDLE handle = nullptr;
    ~CngKey() { if (handle) BCryptDestroyKey(handle); }
};

inline std::string windows_crypto(Operation op, const std::string& key, const std::string& iv,
                                  const std::string& input)
{
    auto ptr = [](const std::string& s) { return reinterpret_cast<PUCHAR>(const_cast<char*>(s.data())); };
    CngKey local;
    ULONG written = 0;
    const auto ec = BCRYPT_ECDH_P256_ALG_HANDLE;
    if (op == Operation::generate) {
        std::string blob(sizeof(BCRYPT_ECCKEY_BLOB)+96,0);
        if (BCryptGenerateKeyPair(ec,&local.handle,256,0)<0 || BCryptFinalizeKeyPair(local.handle,0)<0 ||
            BCryptExportKey(local.handle,nullptr,BCRYPT_ECCPRIVATE_BLOB,ptr(blob),ULONG(blob.size()),&written,0)<0 ||
            written != blob.size()) return {};
        return std::string(1,4) + blob.substr(sizeof(BCRYPT_ECCKEY_BLOB),64) + blob;
    }
    if (op == Operation::agree) {
        CngKey remote;
        BCRYPT_ECCKEY_BLOB header{BCRYPT_ECDH_PUBLIC_P256_MAGIC,32};
        std::string blob(reinterpret_cast<char*>(&header),sizeof header);
        blob += input.substr(1);
        BCRYPT_SECRET_HANDLE secret = nullptr;
        std::string result(32,0);
        if (BCryptImportKeyPair(ec,nullptr,BCRYPT_ECCPRIVATE_BLOB,&local.handle,ptr(key),ULONG(key.size()),0)<0 ||
            BCryptImportKeyPair(ec,nullptr,BCRYPT_ECCPUBLIC_BLOB,&remote.handle,ptr(blob),ULONG(blob.size()),0)<0 ||
            BCryptSecretAgreement(local.handle,remote.handle,&secret,0)<0) return {};
        auto status = BCryptDeriveKey(secret,BCRYPT_KDF_RAW_SECRET,nullptr,ptr(result),32,&written,0);
        BCryptDestroySecret(secret);
        if (status<0 || written!=32) return {};
        std::reverse(result.begin(),result.end()); // CNG raw secret is little endian.
        return result;
    }
    bool seal = op == Operation::seal;
    ULONG n = ULONG(input.size()) - (seal ? 0 : 16);
    if (BCryptGenerateSymmetricKey(BCRYPT_AES_GCM_ALG_HANDLE,&local.handle,nullptr,0,ptr(key),32,0)<0) return {};
    std::string result(n + (seal ? 16 : 0),0);
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce = ptr(iv);
    info.cbNonce = 12;
    info.pbTag = (seal ? ptr(result) : ptr(input)) + n;
    info.cbTag = 16;
    auto transform = seal ? BCryptEncrypt : BCryptDecrypt;
    if (transform(local.handle,ptr(input),n,&info,nullptr,0,ptr(result),n,&written,0)<0 || written!=n) return {};
    return result;
}
