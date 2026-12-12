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


extern "C" JNIEXPORT jstring JNICALL
Java_com_m64plus_app_Glide64NativeProbe_checkRuntime(JNIEnv* env, jobject,
                                                      jstring configDir,
                                                      jstring dataDir) {
    const char* config = env->GetStringUTFChars(configDir, nullptr);
    const char* data = env->GetStringUTFChars(dataDir, nullptr);
    std::string report;
    void* core = dlopen("libmupen64plus-core.so", RTLD_NOW | RTLD_GLOBAL);
    if (!core) {
        const char* error = dlerror();
        report = std::string("CORE: falha ao carregar: ") + (error ? error : "erro desconhecido");
        env->ReleaseStringUTFChars(configDir, config);
        env->ReleaseStringUTFChars(dataDir, data);
        return env->NewStringUTF(report.c_str());
    }

    using CoreStartup = int (*)(int, const char*, const char*, void*, void*, void*, void*);
    using CoreShutdown = int (*)();
    using CoreAttachPlugin = int (*)(int, void*);
    using CoreDetachPlugin = int (*)(int);
    using OverrideVideo = void (*)();
    auto startupCore = reinterpret_cast<CoreStartup>(dlsym(core, "CoreStartup"));
    auto shutdownCore = reinterpret_cast<CoreShutdown>(dlsym(core, "CoreShutdown"));
    auto attach = reinterpret_cast<CoreAttachPlugin>(dlsym(core, "CoreAttachPlugin"));
    auto detach = reinterpret_cast<CoreDetachPlugin>(dlsym(core, "CoreDetachPlugin"));

    void* bridge = dlopen("libae-bridge.so", RTLD_NOW | RTLD_GLOBAL);
    auto overrideVideo = bridge ? reinterpret_cast<OverrideVideo>(dlsym(bridge, "overrideAeVidExtFuncs")) : nullptr;

    if (!startupCore || !shutdownCore || !attach || !detach || !overrideVideo) {
        report = "FALHA: APIs do núcleo ou ponte EGL incompletas.";
        if (bridge) dlclose(bridge);
        dlclose(core);
        env->ReleaseStringUTFChars(configDir, config);
        env->ReleaseStringUTFChars(dataDir, data);
        return env->NewStringUTF(report.c_str());
    }

    const int coreResult = startupCore(0x20001, config, data, nullptr, nullptr, nullptr, nullptr);
    report = "CoreStartup: " + std::string(coreResult == 0 ? "OK" : "ERRO " + std::to_string(coreResult));
    if (coreResult != 0) {
        dlclose(bridge);
        dlclose(core);
        env->ReleaseStringUTFChars(configDir, config);
        env->ReleaseStringUTFChars(dataDir, data);
        return env->NewStringUTF(report.c_str());
    }
    overrideVideo();
    report += "\nPonte de vídeo Android: preparada";

    struct RuntimePlugin { const char* file; const char* context; int type; const char* label; };
    const RuntimePlugin plugins[] = {
        {"libmupen64plus-rsp-hle.so", "mupen64plus-rsp-hle", 1, "RSP HLE"},
        {"libmupen64plus-video-glide64mk2-egl.so", "mupen64plus-video-glide64mk2-egl", 2, "Glide64 EGL"},
        {"libmupen64plus-audio-android.so", "mupen64plus-audio-android", 3, "Áudio Android"},
        {"libmupen64plus-input-android.so", "mupen64plus-input-android", 4, "Entrada Android"},
    };
    struct Started { void* handle; int type; Shutdown shutdown; };
    std::vector<Started> started;
    std::vector<void*> handles;
    for (const auto& plugin : plugins) {
        void* handle = dlopen(plugin.file, RTLD_NOW | RTLD_LOCAL);
        if (!handle) {
            const char* error = dlerror();
            report += "\n" + std::string(plugin.label) + ": dlopen falhou: " + (error ? error : "erro");
            break;
        }
        handles.push_back(handle);
        auto pluginStartup = reinterpret_cast<Startup>(dlsym(handle, "PluginStartup"));
        auto pluginShutdown = reinterpret_cast<Shutdown>(dlsym(handle, "PluginShutdown"));
        if (!pluginStartup || !pluginShutdown) {
            report += "\n" + std::string(plugin.label) + ": API de plugin incompleta";
            break;
        }
        const std::string context(plugin.context);
        const int pluginResult = pluginStartup(core, const_cast<char*>(context.c_str()), nullptr);
        if (pluginResult != 0) {
            report += "\n" + std::string(plugin.label) + ": PluginStartup ERRO " + std::to_string(pluginResult);
            break;
        }
        const int attachResult = attach(plugin.type, handle);
        if (attachResult != 0) {
            pluginShutdown();
            report += "\n" + std::string(plugin.label) + ": CoreAttachPlugin ERRO " + std::to_string(attachResult);
            break;
        }
        started.push_back({handle, plugin.type, pluginShutdown});
        report += "\n" + std::string(plugin.label) + ": inicializado e conectado";
    }

    for (auto it = started.rbegin(); it != started.rend(); ++it) {
        detach(it->type);
        it->shutdown();
    }
    const int shutdownResult = shutdownCore();
    report += "\nCoreShutdown: " + std::string(shutdownResult == 0 ? "OK" : "ERRO " + std::to_string(shutdownResult));
    for (auto it = handles.rbegin(); it != handles.rend(); ++it) dlclose(*it);
    dlclose(bridge);
    dlclose(core);
    env->ReleaseStringUTFChars(configDir, config);
    env->ReleaseStringUTFChars(dataDir, data);
    report += "\n\nEste teste valida inicialização/conexão; ainda não abre ROM nem cria uma sessão EGL de jogo.";
    return env->NewStringUTF(report.c_str());
}
