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


#include <fstream>
#include <iterator>
#include <limits>
#include <atomic>
#include <chrono>
#include <thread>

namespace {
std::atomic<int> g_glide64RenderedFrames{0};
void glide64FrameCallback() { g_glide64RenderedFrames.fetch_add(1, std::memory_order_relaxed); }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_m64plus_app_Glide64NativeProbe_checkRomAttach(
        JNIEnv* env, jobject, jobject surface, jstring romPath,
        jstring configDir, jstring dataDir) {
    const char* romPathChars = env->GetStringUTFChars(romPath, nullptr);
    const char* config = env->GetStringUTFChars(configDir, nullptr);
    const char* data = env->GetStringUTFChars(dataDir, nullptr);
    std::string report;
    auto finish = [&](const std::string& value) -> jstring {
        env->ReleaseStringUTFChars(romPath, romPathChars);
        env->ReleaseStringUTFChars(configDir, config);
        env->ReleaseStringUTFChars(dataDir, data);
        return env->NewStringUTF(value.c_str());
    };

    std::ifstream romFile(romPathChars, std::ios::binary | std::ios::ate);
    if (!romFile) return finish("ROM: não foi possível abrir o arquivo.");
    const std::streamsize romSize = romFile.tellg();
    if (romSize <= 0 || romSize > std::numeric_limits<int>::max())
        return finish("ROM: tamanho inválido.");
    std::vector<unsigned char> rom(static_cast<size_t>(romSize));
    romFile.seekg(0, std::ios::beg);
    if (!romFile.read(reinterpret_cast<char*>(rom.data()), romSize))
        return finish("ROM: falha ao ler os dados.");

    void* core = dlopen("libmupen64plus-core.so", RTLD_NOW | RTLD_GLOBAL);
    if (!core) {
        const char* error = dlerror();
        return finish(std::string("CORE: falha ao carregar: ") + (error ? error : "erro desconhecido"));
    }
    using CoreStartupFn = int (*)(int, const char*, const char*, void*, void*, void*, void*);
    using CoreShutdownFn = int (*)();
    using CoreAttachFn = int (*)(int, void*);
    using CoreDetachFn = int (*)(int);
    using CoreCommandFn = int (*)(int, int, void*);
    using PluginStartupFn = int (*)(void*, void*, void*);
    using PluginShutdownFn = int (*)();
    using SetWindowFn = void (*)(JNIEnv*, jobject);
    using VoidFn = void (*)();

    auto coreStartup = reinterpret_cast<CoreStartupFn>(dlsym(core, "CoreStartup"));
    auto coreShutdown = reinterpret_cast<CoreShutdownFn>(dlsym(core, "CoreShutdown"));
    auto coreAttach = reinterpret_cast<CoreAttachFn>(dlsym(core, "CoreAttachPlugin"));
    auto coreDetach = reinterpret_cast<CoreDetachFn>(dlsym(core, "CoreDetachPlugin"));
    auto coreCommand = reinterpret_cast<CoreCommandFn>(dlsym(core, "CoreDoCommand"));

    void* bridge = dlopen("libae-bridge.so", RTLD_NOW | RTLD_GLOBAL);
    auto overrideVideo = bridge ? reinterpret_cast<VoidFn>(dlsym(bridge, "overrideAeVidExtFuncs")) : nullptr;
    auto setWindow = bridge ? reinterpret_cast<SetWindowFn>(dlsym(bridge, "setNativeWindow")) : nullptr;
    auto unsetWindow = bridge ? reinterpret_cast<VoidFn>(dlsym(bridge, "unsetNativeWindow")) : nullptr;
    auto destroySurface = bridge ? reinterpret_cast<VoidFn>(dlsym(bridge, "emuDestroySurface")) : nullptr;

    if (!coreStartup || !coreShutdown || !coreAttach || !coreDetach || !coreCommand ||
        !overrideVideo || !setWindow || !unsetWindow) {
        if (bridge) dlclose(bridge);
        dlclose(core);
        return finish("FALHA: API do núcleo ou ponte EGL incompleta.");
    }

    overrideVideo();
    setWindow(env, surface);

    bool coreStarted = false;
    bool romOpened = false;
    struct PluginState {
        const char* file;
        const char* context;
        const char* label;
        int type;
        void* handle = nullptr;
        PluginShutdownFn shutdown = nullptr;
        bool started = false;
        bool attached = false;
    };
    // O Core exige a ordem de conexão: vídeo, áudio, entrada e RSP.
    PluginState plugins[] = {
        {"libmupen64plus-video-glide64mk2-egl.so", "mupen64plus-video-glide64mk2-egl", "Glide64 EGL", 2},
        {"libmupen64plus-audio-android.so", "mupen64plus-audio-android", "Áudio Android", 3},
        {"libmupen64plus-input-android.so", "mupen64plus-input-android", "Entrada Android", 4},
        {"libmupen64plus-rsp-hle.so", "mupen64plus-rsp-hle", "RSP HLE", 1},
    };

    int result = coreStartup(0x00020001, config, data, nullptr, nullptr, nullptr, nullptr);
    report = "CoreStartup: " + std::string(result == 0 ? "OK" : "ERRO " + std::to_string(result));
    coreStarted = result == 0;

    if (coreStarted) {
        for (auto& plugin : plugins) {
            plugin.handle = dlopen(plugin.file, RTLD_NOW | RTLD_LOCAL);
            if (!plugin.handle) {
                const char* error = dlerror();
                report += "\n" + std::string(plugin.label) + ": dlopen ERRO: " + (error ? error : "desconhecido");
                break;
            }
            auto startup = reinterpret_cast<PluginStartupFn>(dlsym(plugin.handle, "PluginStartup"));
            plugin.shutdown = reinterpret_cast<PluginShutdownFn>(dlsym(plugin.handle, "PluginShutdown"));
            if (!startup || !plugin.shutdown) {
                report += "\n" + std::string(plugin.label) + ": API incompleta";
                break;
            }
            std::string context(plugin.context);
            result = startup(core, const_cast<char*>(context.c_str()), nullptr);
            if (result != 0) {
                report += "\n" + std::string(plugin.label) + ": PluginStartup ERRO " + std::to_string(result);
                break;
            }
            plugin.started = true;
            report += "\n" + std::string(plugin.label) + ": PluginStartup OK";
        }
    }

    bool allStarted = coreStarted;
    for (const auto& plugin : plugins) allStarted = allStarted && plugin.started;
    if (allStarted) {
        result = coreCommand(1, static_cast<int>(rom.size()), rom.data()); // M64CMD_ROM_OPEN
        report += "\nM64CMD_ROM_OPEN: " + std::string(result == 0 ? "OK" : "ERRO " + std::to_string(result));
        romOpened = result == 0;
    }

    if (romOpened) {
        for (auto& plugin : plugins) {
            result = coreAttach(plugin.type, plugin.handle);
            report += "\nCoreAttachPlugin " + std::string(plugin.label) + ": " +
                      (result == 0 ? "OK" : "ERRO " + std::to_string(result));
            if (result != 0) break;
            plugin.attached = true;
        }
    }

    int executeResult = -1;
    int stopResult = -1;
    int renderedFrames = 0;
    bool stopRequested = false;
    bool allAttached = romOpened;
    for (const auto& plugin : plugins) allAttached = allAttached && plugin.attached;
    if (allAttached) {
        // Exercita a ponte JNI real do plugin de entrada depois que ele foi iniciado
        // e conectado ao Core. A classe Java carrega a mesma biblioteca já aberta acima.
        jclass inputClass = env->FindClass("paulscode/android/mupen64plusae/jni/NativeInput");
        if (!inputClass || env->ExceptionCheck()) {
            if (env->ExceptionCheck()) env->ExceptionClear();
            report += "\\nJNI NativeInput: classe Java não encontrada";
        } else {
            jmethodID inputInit = env->GetStaticMethodID(inputClass, "init", "()V");
            jmethodID inputConfig = env->GetStaticMethodID(inputClass, "setConfig", "(IZI)V");
            jmethodID inputState = env->GetStaticMethodID(inputClass, "setState", "(I[ZDDZ)V");
            if (!inputInit || !inputConfig || !inputState || env->ExceptionCheck()) {
                if (env->ExceptionCheck()) env->ExceptionClear();
                report += "\\nJNI NativeInput: assinatura JNI incompatível";
            } else {
                env->CallStaticVoidMethod(inputClass, inputInit);
                if (env->ExceptionCheck()) {
                    env->ExceptionClear();
                    report += "\\nJNI NativeInput.init: ERRO";
                } else {
                    env->CallStaticVoidMethod(inputClass, inputConfig, 0, JNI_TRUE, 1);
                    jbooleanArray neutralButtons = env->NewBooleanArray(16);
                    if (neutralButtons) {
                        env->CallStaticVoidMethod(inputClass, inputState, 0, neutralButtons,
                                                   0.0, 0.0, JNI_FALSE);
                        env->DeleteLocalRef(neutralButtons);
                    }
                    if (env->ExceptionCheck()) {
                        env->ExceptionClear();
                        report += "\\nJNI NativeInput configuração: ERRO";
                    } else {
                        report += "\\nJNI NativeInput: init/config/state OK";
                    }
                }
            }
            env->DeleteLocalRef(inputClass);
        }

        g_glide64RenderedFrames.store(0, std::memory_order_relaxed);
        const int callbackResult = coreCommand(15, 0, reinterpret_cast<void*>(glide64FrameCallback)); // M64CMD_SET_FRAME_CALLBACK
        report += "\nCallback de quadro: " + std::string(callbackResult == 0 ? "OK" : "ERRO " + std::to_string(callbackResult));
        std::atomic<bool> executeReturned{false};
        std::thread executeThread([&]() {
            executeResult = coreCommand(5, 0, nullptr); // M64CMD_EXECUTE bloqueia até STOP
            executeReturned.store(true, std::memory_order_release);
        });
        // Deixa o núcleo executar por cinco segundos para validar inicialização e renderização.
        std::this_thread::sleep_for(std::chrono::seconds(5));
        if (!executeReturned.load(std::memory_order_acquire)) {
            stopResult = coreCommand(6, 0, nullptr); // M64CMD_STOP assíncrono
            stopRequested = true;
        }
        executeThread.join();
        renderedFrames = g_glide64RenderedFrames.load(std::memory_order_relaxed);
        coreCommand(15, 0, nullptr); // remove o callback
        report += "\nM64CMD_EXECUTE: " + std::string(executeResult == 0 ? "retornou OK" : "retornou ERRO " + std::to_string(executeResult));
        report += "\nM64CMD_STOP: " + std::string(stopRequested ? (stopResult == 0 ? "OK" : "ERRO " + std::to_string(stopResult)) : "não necessário");
        report += "\nQuadros processados: " + std::to_string(renderedFrames);
        report += "\nJanela de execução: 5 segundos";
    }

    for (auto it = std::rbegin(plugins); it != std::rend(plugins); ++it) {
        if (it->attached) coreDetach(it->type);
    }
    if (romOpened) {
        result = coreCommand(2, 0, nullptr); // M64CMD_ROM_CLOSE
        report += "\nM64CMD_ROM_CLOSE: " + std::string(result == 0 ? "OK" : "ERRO " + std::to_string(result));
    }
    for (auto it = std::rbegin(plugins); it != std::rend(plugins); ++it) {
        if (it->started && it->shutdown) it->shutdown();
        if (it->handle) dlclose(it->handle);
    }
    if (coreStarted) {
        result = coreShutdown();
        report += "\nCoreShutdown: " + std::string(result == 0 ? "OK" : "ERRO " + std::to_string(result));
    }
    unsetWindow();
    if (destroySurface) destroySurface();
    dlclose(bridge);
    dlclose(core);
    report += "\n\nTeste de execução Glide64 concluído. O contador de quadros é informado acima.";
    return finish(report);
}
