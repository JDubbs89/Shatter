#include <jni.h>
#include "../network.hpp"

using shatter::link::Endpoint;
static std::string text(JNIEnv* env, jstring value)
{
    auto chars = env->GetStringUTFChars(value, nullptr);
    std::string result(chars);
    env->ReleaseStringUTFChars(value, chars);
    return result;
}

extern "C" JNIEXPORT jlong JNICALL
Java_org_shatter_link_LinkService_open(JNIEnv* env, jclass, jstring name, jstring code, jboolean encrypt)
{
    try {
        return reinterpret_cast<jlong>(new Endpoint(text(env, name), text(env, code), false, nullptr, 0, encrypt));
    } catch (const std::exception& e) {
        env->ThrowNew(env->FindClass("java/io/IOException"), e.what());
        return 0;
    }
}

extern "C" JNIEXPORT jint JNICALL
Java_org_shatter_link_LinkService_transfer(JNIEnv* env, jclass, jlong ptr, jobject buffer, jint bytes)
{
    auto* endpoint = reinterpret_cast<Endpoint*>(ptr);
    if (!endpoint->alive()) return -1;
    auto* pcm = env->GetDirectBufferAddress(buffer);
    if (!pcm || env->GetDirectBufferCapacity(buffer) < std::max(1024, int(bytes))) return -1;
    if (bytes == 0) return endpoint->read(pcm) * 4;
    return endpoint->write(pcm, bytes / 4) ? bytes : -1;
}

extern "C" JNIEXPORT void JNICALL
Java_org_shatter_link_LinkService_close(JNIEnv*, jclass, jlong ptr)
{
    delete reinterpret_cast<Endpoint*>(ptr);
}

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* machine, void*)
{
    using namespace shatter::link;
    vm = machine;
    JNIEnv* env = nullptr;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
    service = static_cast<jclass>(env->NewGlobalRef(env->FindClass("org/shatter/link/LinkService")));
    if (!service) return JNI_ERR;
    authenticate = env->GetStaticMethodID(service, "authenticate", "([B[B)[B");
    if (!authenticate) return JNI_ERR;
    crypt_method = env->GetStaticMethodID(service,"crypt","(I[B[B[B)[B");
    return crypt_method ? JNI_VERSION_1_6 : JNI_ERR;
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_shatter_link_LinkService_browse(JNIEnv* env, jclass)
{
    try { return env->NewStringUTF(shatter::link::scan().c_str()); }
    catch (const std::exception& e) {
        env->ThrowNew(env->FindClass("java/io/IOException"), e.what());
        return nullptr;
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_shatter_link_LinkService_state(JNIEnv* env, jclass, jlong ptr)
{
    return env->NewStringUTF(reinterpret_cast<Endpoint*>(ptr)->state().c_str());
}
