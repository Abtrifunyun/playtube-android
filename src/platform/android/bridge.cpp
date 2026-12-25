#include "platform/android/bridge.hpp"

#include <SDL.h>
#include <SDL_system.h>
#include <jni.h>

#include <mutex>
#include <utility>

#include "core/log.hpp"

namespace playtube::platform::bridge {

namespace {

constexpr const char* kActivity = "personal/playtube/android/PlaytubeActivity";

std::mutex gMutex;
std::vector<Message> gInbox;

struct Methods {
    jclass owner = nullptr;
    jmethodID command = nullptr;
    jmethodID ask = nullptr;
};

const Methods& methods(JNIEnv* env) {
    static Methods found;
    if (found.owner == nullptr) {
        jclass local = env->FindClass(kActivity);
        if (local == nullptr) {
            env->ExceptionClear();
            return found;
        }
        found.owner = static_cast<jclass>(env->NewGlobalRef(local));
        env->DeleteLocalRef(local);
        found.command = env->GetStaticMethodID(found.owner, "command", "([B[B[BD)V");
        found.ask = env->GetStaticMethodID(found.owner, "ask", "([B[B)[B");
        if (env->ExceptionCheck() != JNI_FALSE) {
            env->ExceptionClear();
            PF_LOG_ERROR("bridge: the activity lacks its methods");
        }
    }
    return found;
}

jbyteArray bytesOf(JNIEnv* env, const std::string& text) {
    const auto size = static_cast<jsize>(text.size());
    jbyteArray array = env->NewByteArray(size);
    if (array != nullptr && size > 0) {
        env->SetByteArrayRegion(array, 0, size, reinterpret_cast<const jbyte*>(text.data()));
    }
    return array;
}

std::string textOf(JNIEnv* env, jbyteArray array) {
    if (array == nullptr) {
        return {};
    }
    const jsize size = env->GetArrayLength(array);
    std::string out(static_cast<std::size_t>(size), '\0');
    if (size > 0) {
        env->GetByteArrayRegion(array, 0, size, reinterpret_cast<jbyte*>(out.data()));
    }
    return out;
}

void clearException(JNIEnv* env, const std::string& name) {
    if (env->ExceptionCheck() != JNI_FALSE) {
        env->ExceptionDescribe();
        env->ExceptionClear();
        PF_LOG_WARN("bridge: %s threw", name.c_str());
    }
}

}  // namespace

void send(const std::string& name, const std::string& text, const std::string& extra, double number) {
    auto* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    if (env == nullptr) {
        return;
    }
    const Methods& m = methods(env);
    if (m.owner == nullptr || m.command == nullptr) {
        return;
    }
    jbyteArray a = bytesOf(env, name);
    jbyteArray b = bytesOf(env, text);
    jbyteArray c = bytesOf(env, extra);
    env->CallStaticVoidMethod(m.owner, m.command, a, b, c, static_cast<jdouble>(number));
    clearException(env, name);
    env->DeleteLocalRef(a);
    env->DeleteLocalRef(b);
    env->DeleteLocalRef(c);
}

std::string ask(const std::string& name, const std::string& text) {
    auto* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    if (env == nullptr) {
        return {};
    }
    const Methods& m = methods(env);
    if (m.owner == nullptr || m.ask == nullptr) {
        return {};
    }
    jbyteArray a = bytesOf(env, name);
    jbyteArray b = bytesOf(env, text);
    auto* reply = static_cast<jbyteArray>(env->CallStaticObjectMethod(m.owner, m.ask, a, b));
    clearException(env, name);
    std::string out = textOf(env, reply);
    env->DeleteLocalRef(a);
    env->DeleteLocalRef(b);
    if (reply != nullptr) {
        env->DeleteLocalRef(reply);
    }
    return out;
}

std::vector<Message> take() {
    std::lock_guard<std::mutex> lock(gMutex);
    std::vector<Message> out;
    out.swap(gInbox);
    return out;
}

}  // namespace playtube::platform::bridge

extern "C" JNIEXPORT void JNICALL Java_personal_playtube_android_PlaytubeActivity_nativeMessage(
    JNIEnv* env, jclass, jbyteArray name, jbyteArray text, jbyteArray extra, jdouble number) {
    using namespace playtube::platform::bridge;
    Message message{textOf(env, name), textOf(env, text), textOf(env, extra), number};
    std::lock_guard<std::mutex> lock(gMutex);
    gInbox.push_back(std::move(message));
}
