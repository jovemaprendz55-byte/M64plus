#include <jni.h>
#include <dlfcn.h>
#include <string>
#include <vector>
#include <android/log.h>

namespace {
struct Plugin {
    const char* library;
    const char* label;
    int expectedType;
};

using GetVersion = int (*)(int*, int*, int*, const char**, int*);

std::string checkPlugin(const Plugin& plugin) {
    void* handle = dlopen(plugin.library, RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        const char* error = dlerror();
        return std::string(plugin.label) + ": FALHA AO CARREGAR: " + (error ? error : "erro desconhecido");
    }

    dlerror();
    auto getVersion = reinterpret_cast<GetVersion>(dlsym(handle, "PluginGetVersion"));
    const char* symbolError = dlerror();
    if (!getVersion || symbolError) {
        return std::string(plugin.label) + ": PluginGetVersion ausente";
    }

    int type = 0, version = 0, api = 0, capabilities = 0;
    const char* name = nullptr;
    const int result = getVersion(&type, &version, &api, &name, &capabilities);
    if (result != 0) {
        return std::string(plugin.label) + ": PluginGetVersion retornou erro " + std::to_string(result);
    }
    if (type != plugin.expectedType) {
        return std::string(plugin.label) + ": tipo incorreto (" + std::to_string(type) + ")";
    }

    std::string output = std::string(plugin.label) + ": OK";
    output += " | " + std::string(name ? name : "sem nome");
    output += " | API " + std::to_string(api);
    output += " | versão " + std::to_string(version);
    return output;
}
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_m64plus_app_Glide64NativeProbe_check(JNIEnv* env, jobject /* thiz */) {
    const char* coreName = "libmupen64plus-core.so";
    void* core = dlopen(coreName, RTLD_NOW | RTLD_LOCAL);
    if (!core) {
        const char* error = dlerror();
        const std::string message = std::string("CORE: FALHA AO CARREGAR: ") + (error ? error : "erro desconhecido");
        return env->NewStringUTF(message.c_str());
    }

    const Plugin plugins[] = {
        {"libmupen64plus-video-glide64mk2-egl.so", "Glide64mk2 EGL", 2},
        {"libmupen64plus-rsp-hle.so", "RSP HLE", 1},
        {"libmupen64plus-audio-android.so", "Áudio Android", 3},
        {"libmupen64plus-input-android.so", "Entrada Android", 4},
    };

    std::string report = "CORE: OK";
    for (const auto& plugin : plugins) {
        report += "\n" + checkPlugin(plugin);
    }
    return env->NewStringUTF(report.c_str());
}
