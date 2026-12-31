#include <jni.h>
#include "../network.hpp"
#include <sstream>

using shatter::link::Endpoint;
static std::string text(JNIEnv* env, jstring value)
{
    auto chars = env->GetStringUTFChars(value, nullptr);
    std::string result(chars);
    env->ReleaseStringUTFChars(value, chars);
    return result;
}

extern "C" JNIEXPORT jlong JNICALL
Java_org_shatter_link_LinkService_open(JNIEnv* env, jclass, jstring name, jstring code, jboolean encrypt,
                                       jstring saved, jstring self, jstring device)
{
    try {
        const shatter::link::Device own{text(env, self), shatter::link::device_name(text(env, device))};
        if (const auto line = text(env, saved); !line.empty()) {
            shatter::link::Saved link;
            if (!shatter::link::Saved::parse(line, link)) throw std::runtime_error("Saved device is damaged. Pair it again");
            return reinterpret_cast<jlong>(new Endpoint(link, own));
        }
        return reinterpret_cast<jlong>(new Endpoint(text(env, name), text(env, code), false, nullptr, encrypt, own));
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
    if (bytes == 0) return endpoint->read(pcm) * 4; // 5 ms, without waiting.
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

extern "C" JNIEXPORT jstring JNICALL
Java_org_shatter_link_LinkService_saved(JNIEnv* env, jclass, jlong ptr)
{
    shatter::link::Saved link;
    return env->NewStringUTF(reinterpret_cast<Endpoint*>(ptr)->saved(link) ? link.format().c_str() : "");
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_shatter_link_LinkService_savedId(JNIEnv* env, jclass, jstring line)
{
    shatter::link::Saved link;
    // A console peer shares channels, which this app does not support.
    return env->NewStringUTF(shatter::link::Saved::parse(text(env, line), link) && !link.peer ? link.id().c_str() : "");
}

extern "C" JNIEXPORT jlong JNICALL
Java_org_shatter_link_LinkService_openDirectory(JNIEnv* env, jclass, jstring lines)
{
    std::vector<shatter::link::Saved> links;
    std::istringstream in(text(env, lines));
    for (std::string line; std::getline(in, line);)
        if (shatter::link::Saved link; shatter::link::Saved::parse(line, link)) links.push_back(link);
    auto* directory = new shatter::link::Directory;
    directory->set(links);
    return reinterpret_cast<jlong>(directory);
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_shatter_link_LinkService_pollDirectory(JNIEnv* env, jclass, jlong ptr)
{
    auto* directory = reinterpret_cast<shatter::link::Directory*>(ptr);
    std::string rows;
    for (const auto& id : directory->online()) rows += "online " + id + "\n";
    for (const auto& id : directory->take_calls()) rows += "call " + id + "\n";
    return env->NewStringUTF(rows.c_str());
}

extern "C" JNIEXPORT void JNICALL
Java_org_shatter_link_LinkService_closeDirectory(JNIEnv*, jclass, jlong ptr)
{
    delete reinterpret_cast<shatter::link::Directory*>(ptr);
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_shatter_link_LinkService_offer(JNIEnv* env, jclass, jlong ptr)
{
    return env->NewStringUTF(reinterpret_cast<Endpoint*>(ptr)->id().c_str());
}
