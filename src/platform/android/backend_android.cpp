#include <SDL.h>
#include <SDL_system.h>
#include <jni.h>
#include <sys/system_properties.h>

#include <ctime>
#include <string>

extern "C" {
#include <libavcodec/jni.h>
}

#include "core/data_dir.hpp"
#include "core/file_io.hpp"
#include "core/log.hpp"
#include "core/version.hpp"
#include "platform/android/bridge.hpp"
#include "platform/backend.hpp"
#include "platform/language.hpp"
#include "platform/platform.hpp"
#include "platform/remote.hpp"

namespace playtube::platform::backend {

namespace {

constexpr const char* kBundle = "bundle/";

std::string storageRoot() {
    const char* path = SDL_AndroidGetInternalStoragePath();
    return path != nullptr ? path : "/data/local/tmp";
}

bool readAsset(const std::string& name, std::string& out) {
    SDL_RWops* file = SDL_RWFromFile(name.c_str(), "rb");
    if (file == nullptr) {
        return false;
    }
    out.clear();
    char buffer[65536];
    for (;;) {
        const std::size_t got = SDL_RWread(file, buffer, 1, sizeof(buffer));
        if (got == 0) {
            break;
        }
        out.append(buffer, got);
    }
    SDL_RWclose(file);
    return true;
}

std::string extractResources() {
    const std::string target = storageRoot() + "/resources";
    std::string bundled;
    if (!readAsset(std::string(kBundle) + "manifest.txt", bundled)) {
        PF_LOG_ERROR("resources: the bundle has no manifest");
        return target;
    }
    std::string installed;
    if (core::readSmallFile(target + "/manifest.txt", 1u << 20, installed) == core::ReadStatus::Ok &&
        installed == bundled) {
        return target;
    }
    int copied = 0;
    std::size_t lineStart = bundled.find('\n');
    while (lineStart != std::string::npos && lineStart + 1 < bundled.size()) {
        const std::size_t lineEnd = bundled.find('\n', lineStart + 1);
        const std::string name = bundled.substr(
            lineStart + 1, lineEnd == std::string::npos ? std::string::npos : lineEnd - lineStart - 1);
        lineStart = lineEnd;
        if (name.empty()) {
            continue;
        }
        const std::string path = target + "/" + name;
        std::string bytes;
        if (!readAsset(kBundle + name, bytes) || !core::makeDirs(path.substr(0, path.rfind('/'))) ||
            !core::writeFileAtomic(path, bytes)) {
            PF_LOG_ERROR("resources: cannot copy %s", name.c_str());
            return target;
        }
        ++copied;
    }
    core::writeFileAtomic(target + "/manifest.txt", bundled);
    PF_LOG_INFO("resources: %d files copied to %s", copied, target.c_str());
    return target;
}

}  // namespace

void postInit() {
    char level[PROP_VALUE_MAX] = {};
    if (__system_property_get("debug.playtube.log", level) > 0 && std::string(level) == "debug") {
        log::setLevel(log::Level::Debug);
        PF_LOG_INFO("debug logging on (debug.playtube.log)");
    }
    auto* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    JavaVM* vm = nullptr;
    if (env != nullptr && env->GetJavaVM(&vm) == JNI_OK && vm != nullptr) {
        av_jni_set_java_vm(vm, nullptr);
    } else {
        PF_LOG_WARN("no Java VM for FFmpeg: hardware decoding will not start");
    }
}

std::string defaultDataDir() { return storageRoot() + "/" + core::appFolder(); }

int utcOffsetMinutes(std::int64_t utcSeconds) {
    const std::time_t t = static_cast<std::time_t>(utcSeconds);
    std::tm local{};
    if (localtime_r(&t, &local) == nullptr) {
        return 0;
    }
    return static_cast<int>(local.tm_gmtoff / 60);
}

std::string firmwareVersion() { return {}; }
bool proMode() { return false; }

std::string systemLanguage() {
    std::string posix;
    if (SDL_Locale* locales = SDL_GetPreferredLocales()) {
        if (locales[0].language != nullptr) {
            posix = locales[0].language;
            if (locales[0].country != nullptr) {
                posix += "_";
                posix += locales[0].country;
            }
        }
        SDL_free(locales);
    }
    return languageFromPosix(posix);
}

bool readRemote(std::uint32_t& buttons, std::uint8_t& key) {
    (void)buttons;
    (void)key;
    return false;
}

std::string resourceDir() {
    static const std::string dir = extractResources();
    return dir;
}

}  // namespace playtube::platform::backend

namespace playtube::platform {

void haptic() { bridge::send("haptic"); }

}  // namespace playtube::platform
