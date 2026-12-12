#include <jni.h>
#include <dlfcn.h>
#include <string>
#include <vector>

namespace {
struct Plugin {
    const char* library;
    const char* label;
    int expectedType;
};
using GetVersion = int (*)(int*, int*, int*, const char**, int*);
using Startup = int (*)(void*, void*, void*);
using Shutdown = int (*)();

bool hasSymbol(void* handle, const char* symbol) {
    dlerror();
    return dlsym(handle, symbol) != nullptr && dlerror() == nullptr;
}

std::string checkPlugin(const Plugin& plugin, std::vector<void*>& handles, void* core) {
    void* handle = dlopen(plugin.library, RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        const char* error = dlerror();
        return std::string(plugin.label) + ": FALHA AO CARREGAR: " + (error ? error : "erro desconhecido");
    }
    handles.push_back(handle);

    auto getVersion = reinterpret_cast<GetVersion>(dlsym(handle, "PluginGetVersion"));
    auto startup = reinterpret_cast<Startup>(dlsym(handle, "PluginStartup"));
    auto shutdown = reinterpret_cast<Shutdown>(dlsym(handle, "PluginShutdown"));
    if (!getVersion || !startup || !shutdown)
        return std::string(plugin.label) + ": FALTA PluginGetVersion/PluginStartup/PluginShutdown";

    int type = 0, version = 0, api = 0, capabilities = 0;
    const char* name = nullptr;
    const int result = getVersion(&type, &version, &api, &name, &capabilities);
    if (result != 0)
        return std::string(plugin.label) + ": PluginGetVersion retornou erro " + std::to_string(result);
    if (type != plugin.expectedType)
        return std::string(plugin.label) + ": tipo incorreto (" + std::to_string(type) + ")";

    std::string output = std::string(plugin.label) + ": API pronta";
    output += " | " + std::string(name ? name : "sem nome");
    output += " | API " + std::to_string(api);
    output += " | versão " + std::to_string(version);
    output += " | inicialização exportada";
    return output;
}
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_m64plus_app_Glide64NativeProbe_check(JNIEnv* env, jobject) {
    std::vector<void*> handles;
    void* core = dlopen("libmupen64plus-core.so", RTLD_NOW | RTLD_GLOBAL);
    if (!core) {
        const char* error = dlerror();
        const std::string message = std::string("CORE: FALHA AO CARREGAR: ") + (error ? error : "erro desconhecido");
        return env->NewStringUTF(message.c_str());
    }
    handles.push_back(core);

    std::string report = "CORE: biblioteca carregada";
    const char* coreSymbols[] = {"CoreStartup", "CoreShutdown", "CoreAttachPlugin", "CoreDetachPlugin", "CoreDoCommand"};
    for (const char* symbol : coreSymbols) {
        report += std::string("\nCORE ") + symbol + (hasSymbol(core, symbol) ? ": OK" : ": AUSENTE");
    }

    void* bridge = dlopen("libae-bridge.so", RTLD_NOW | RTLD_GLOBAL);
    if (!bridge) {
        const char* error = dlerror();
        report += std::string("\nAE-BRIDGE: FALHA: ") + (error ? error : "erro desconhecido");
    } else {
        handles.push_back(bridge);
        const char* bridgeSymbols[] = {"setNativeWindow", "unsetNativeWindow", "overrideAeVidExtFuncs", "loadLibrary", "unloadLibrary"};
        for (const char* symbol : bridgeSymbols)
            report += std::string("\nAE-BRIDGE ") + symbol + (hasSymbol(bridge, symbol) ? ": OK" : ": AUSENTE");
    }

    const Plugin plugins[] = {
        {"libmupen64plus-video-glide64mk2-egl.so", "Glide64mk2 EGL", 2},
        {"libmupen64plus-rsp-hle.so", "RSP HLE", 1},
        {"libmupen64plus-audio-android.so", "Áudio Android", 3},
        {"libmupen64plus-input-android.so", "Entrada Android", 4},
    };
    for (const auto& plugin : plugins)
        report += "\n" + checkPlugin(plugin, handles, core);

    for (auto it = handles.rbegin(); it != handles.rend(); ++it) dlclose(*it);
    return env->NewStringUTF(report.c_str());
}
