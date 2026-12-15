#include <jni.h>
#include <dlfcn.h>
#include <string>
#include <vector>
#include <atomic>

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

    g_glideStateResult.store(0, std::memory_order_release);
    int result = coreStartup(0x00020001, config, data, nullptr, nullptr, nullptr, persistentStateCallback);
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

// Persistent Glide64 session. The execute command blocks, so it always runs
// on its own worker; all teardown is serialized after that worker has stopped.
#include <mutex>
#include <memory>
namespace {
using GStateCallback = void (*)(void*, int, int);
using GCoreStartup = int (*)(int, const char*, const char*, void*, void*, void*, GStateCallback);
using GCoreShutdown = int (*)();
using GCoreAttach = int (*)(int, void*);
using GCoreDetach = int (*)(int);
using GCoreCommand = int (*)(int, int, void*);
using GPluginStartup = int (*)(void*, void*, void*);
using GPluginShutdown = int (*)();
using GSetWindow = void (*)(JNIEnv*, jobject);
using GVoid = void (*)();

struct GPluginState {
    const char* file;
    const char* context;
    int type;
    void* handle = nullptr;
    GPluginShutdown shutdown = nullptr;
    bool started = false;
    bool attached = false;
};
struct GlideSession {
    void* core = nullptr;
    void* bridge = nullptr;
    GCoreShutdown shutdownCore = nullptr;
    GCoreDetach detach = nullptr;
    GCoreCommand command = nullptr;
    GVoid unsetWindow = nullptr;
    GVoid destroySurface = nullptr;
    GSetWindow setWindow = nullptr;
    std::vector<unsigned char> rom;
    GPluginState plugins[4] = {
        {"libmupen64plus-video-glide64mk2-egl.so", "mupen64plus-video-glide64mk2-egl", 2},
        {"libmupen64plus-audio-android.so", "mupen64plus-audio-android", 3},
        {"libmupen64plus-input-android.so", "mupen64plus-input-android", 4},
        {"libmupen64plus-rsp-hle.so", "mupen64plus-rsp-hle", 1}
    };
    std::thread executeThread;
    std::atomic<bool> executeReturned{false};
    std::atomic<int> frames{0};
    bool coreStarted = false;
    bool romOpened = false;
};
std::mutex g_glideSessionMutex;
std::unique_ptr<GlideSession> g_glideSession;
std::atomic<int> g_glideStateResult{0}; // +/-1 load, +/-2 save

void persistentFrameCallback() {
    if (g_glideSession) g_glideSession->frames.fetch_add(1, std::memory_order_relaxed);
}

void persistentStateCallback(void*, int parameter, int value) {
    if (parameter == 10) g_glideStateResult.store(value ? 1 : -1, std::memory_order_release);
    else if (parameter == 11) g_glideStateResult.store(value ? 2 : -2, std::memory_order_release);
}

void stopGlideSessionLocked() {
    if (!g_glideSession) return;
    GlideSession& s = *g_glideSession;
    if (s.command && s.executeThread.joinable() &&
        !s.executeReturned.load(std::memory_order_acquire)) {
        s.command(6, 0, nullptr); // M64CMD_STOP
    }
    if (s.executeThread.joinable()) s.executeThread.join();
    if (s.command && s.coreStarted) s.command(15, 0, nullptr); // clear frame callback
    for (int i = 3; i >= 0; --i) {
        auto& p = s.plugins[i];
        if (p.attached && s.detach) s.detach(p.type);
    }
    if (s.romOpened && s.command) s.command(2, 0, nullptr); // ROM_CLOSE
    for (int i = 3; i >= 0; --i) {
        auto& p = s.plugins[i];
        if (p.started && p.shutdown) p.shutdown();
        if (p.handle) dlclose(p.handle);
    }
    if (s.coreStarted && s.shutdownCore) s.shutdownCore();
    if (s.unsetWindow) s.unsetWindow();
    if (s.destroySurface) s.destroySurface();
    if (s.bridge) dlclose(s.bridge);
    if (s.core) dlclose(s.core);
    g_glideSession.reset();
}
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_m64plus_app_Glide64NativeProbe_nativeGlide64Start(
        JNIEnv* env, jobject, jobject surface, jstring romPath,
        jstring configDir, jstring dataDir) {
    std::lock_guard<std::mutex> guard(g_glideSessionMutex);
    if (g_glideSession) return env->NewStringUTF("Já existe uma sessão Glide64 ativa.");
    const char* romPathChars = env->GetStringUTFChars(romPath, nullptr);
    const char* config = env->GetStringUTFChars(configDir, nullptr);
    const char* data = env->GetStringUTFChars(dataDir, nullptr);
    auto release = [&]() {
        env->ReleaseStringUTFChars(romPath, romPathChars);
        env->ReleaseStringUTFChars(configDir, config);
        env->ReleaseStringUTFChars(dataDir, data);
    };

    auto s = std::make_unique<GlideSession>();
    std::ifstream file(romPathChars, std::ios::binary | std::ios::ate);
    if (!file) { release(); return env->NewStringUTF("Glide64: não foi possível abrir a ROM."); }
    const auto size = file.tellg();
    if (size <= 0 || size > std::numeric_limits<int>::max()) {
        release(); return env->NewStringUTF("Glide64: tamanho de ROM inválido.");
    }
    s->rom.resize(static_cast<size_t>(size));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(s->rom.data()), size)) {
        release(); return env->NewStringUTF("Glide64: falha ao ler a ROM.");
    }

    s->core = dlopen("libmupen64plus-core.so", RTLD_NOW | RTLD_GLOBAL);
    s->bridge = dlopen("libae-bridge.so", RTLD_NOW | RTLD_GLOBAL);
    if (!s->core || !s->bridge) {
        const char* e = dlerror();
        const std::string msg = std::string("Glide64: falha ao carregar Core/bridge: ") + (e ? e : "erro");
        if (s->bridge) dlclose(s->bridge);
        if (s->core) dlclose(s->core);
        release(); return env->NewStringUTF(msg.c_str());
    }
    auto coreStartup = reinterpret_cast<GCoreStartup>(dlsym(s->core, "CoreStartup"));
    s->shutdownCore = reinterpret_cast<GCoreShutdown>(dlsym(s->core, "CoreShutdown"));
    auto attach = reinterpret_cast<GCoreAttach>(dlsym(s->core, "CoreAttachPlugin"));
    s->detach = reinterpret_cast<GCoreDetach>(dlsym(s->core, "CoreDetachPlugin"));
    s->command = reinterpret_cast<GCoreCommand>(dlsym(s->core, "CoreDoCommand"));
    auto overrideVideo = reinterpret_cast<GVoid>(dlsym(s->bridge, "overrideAeVidExtFuncs"));
    s->setWindow = reinterpret_cast<GSetWindow>(dlsym(s->bridge, "setNativeWindow"));
    s->unsetWindow = reinterpret_cast<GVoid>(dlsym(s->bridge, "unsetNativeWindow"));
    s->destroySurface = reinterpret_cast<GVoid>(dlsym(s->bridge, "emuDestroySurface"));
    if (!coreStartup || !s->shutdownCore || !attach || !s->detach || !s->command ||
        !overrideVideo || !s->setWindow || !s->unsetWindow) {
        dlclose(s->bridge); dlclose(s->core);
        release(); return env->NewStringUTF("Glide64: APIs do Core ou EGL incompletas.");
    }

    // A API oficial exige CoreStartup antes de registrar as funções VidExt.
    // Registrar a ponte antes do CoreStartup falha silenciosamente: o core
    // continua usando o backend SDL e a Surface Android fica preta.
    int result = coreStartup(0x00020001, config, data, nullptr, nullptr, nullptr, nullptr);
    if (result != 0) {
        dlclose(s->bridge); dlclose(s->core);
        release();
        return env->NewStringUTF(("Glide64 CoreStartup falhou: " + std::to_string(result)).c_str());
    }
    s->coreStarted = true;
    overrideVideo();
    s->setWindow(env, surface);

    std::string error;
    for (auto& p : s->plugins) {
        p.handle = dlopen(p.file, RTLD_NOW | RTLD_LOCAL);
        if (!p.handle) { const char* e = dlerror(); error = std::string(p.file) + ": " + (e ? e : "dlopen falhou"); break; }
        auto startup = reinterpret_cast<GPluginStartup>(dlsym(p.handle, "PluginStartup"));
        p.shutdown = reinterpret_cast<GPluginShutdown>(dlsym(p.handle, "PluginShutdown"));
        if (!startup || !p.shutdown) { error = std::string(p.file) + ": API incompleta"; break; }
        std::string context(p.context);
        result = startup(s->core, const_cast<char*>(context.c_str()), nullptr);
        if (result != 0) { error = std::string(p.file) + ": PluginStartup " + std::to_string(result); break; }
        p.started = true;
    }
    bool allStarted = error.empty();
    if (allStarted) {
        result = s->command(1, static_cast<int>(s->rom.size()), s->rom.data());
        s->romOpened = result == 0;
        if (!s->romOpened) error = "Glide64 M64CMD_ROM_OPEN: " + std::to_string(result);
    }
    if (error.empty()) {
        for (auto& p : s->plugins) {
            result = attach(p.type, p.handle);
            if (result != 0) { error = std::string(p.file) + ": CoreAttachPlugin " + std::to_string(result); break; }
            p.attached = true;
        }
    }
    if (!error.empty()) {
        g_glideSession = std::move(s);
        stopGlideSessionLocked();
        release();
        return env->NewStringUTF(error.c_str());
    }

    g_glideSession = std::move(s);
    g_glideSession->frames.store(0);
    g_glideSession->command(15, 0, reinterpret_cast<void*>(persistentFrameCallback));
    GlideSession* session = g_glideSession.get();
    session->executeThread = std::thread([session]() {
        session->command(5, 0, nullptr); // M64CMD_EXECUTE
        session->executeReturned.store(true, std::memory_order_release);
    });
    release();
    return env->NewStringUTF("OK: Glide64-Accurate iniciou a sessão contínua.");
}

extern "C" JNIEXPORT void JNICALL
Java_com_m64plus_app_Glide64NativeProbe_nativeGlide64Stop(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> guard(g_glideSessionMutex);
    stopGlideSessionLocked();
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_m64plus_app_Glide64NativeProbe_nativeGlide64SetSurface(
        JNIEnv* env, jobject, jobject surface) {
    std::lock_guard<std::mutex> guard(g_glideSessionMutex);
    if (!g_glideSession || !g_glideSession->setWindow || !surface) return JNI_FALSE;
    // Pause is requested before rebinding so no frame is rendered to the invalid Surface.
    if (g_glideSession->command) g_glideSession->command(7, 0, nullptr);
    if (g_glideSession->unsetWindow) g_glideSession->unsetWindow();
    g_glideSession->setWindow(env, surface);
    return JNI_TRUE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_m64plus_app_Glide64NativeProbe_nativeGlide64SetPaused(JNIEnv*, jobject, jboolean paused) {
    std::lock_guard<std::mutex> guard(g_glideSessionMutex);
    if (g_glideSession && g_glideSession->command) {
        // Mupen64Plus command 7 is pause and 8 is resume.
        g_glideSession->command(paused ? 7 : 8, 0, nullptr);
    }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_m64plus_app_Glide64NativeProbe_nativeGlide64SaveState(
        JNIEnv* env, jobject, jstring path) {
    if (!path) return JNI_FALSE;
    const char* filePath = env->GetStringUTFChars(path, nullptr);
    if (!filePath) return JNI_FALSE;
    std::lock_guard<std::mutex> guard(g_glideSessionMutex);
    g_glideStateResult.store(0, std::memory_order_release);
    const int result = (g_glideSession && g_glideSession->command)
        ? g_glideSession->command(11, 1, const_cast<char*>(filePath)) : -1; // M64CMD_STATE_SAVE
    env->ReleaseStringUTFChars(path, filePath);
    return result == 0 ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_m64plus_app_Glide64NativeProbe_nativeGlide64LoadState(
        JNIEnv* env, jobject, jstring path) {
    if (!path) return JNI_FALSE;
    const char* filePath = env->GetStringUTFChars(path, nullptr);
    if (!filePath) return JNI_FALSE;
    std::lock_guard<std::mutex> guard(g_glideSessionMutex);
    g_glideStateResult.store(0, std::memory_order_release);
    const int result = (g_glideSession && g_glideSession->command)
        ? g_glideSession->command(10, 0, const_cast<char*>(filePath)) : -1; // M64CMD_STATE_LOAD
    env->ReleaseStringUTFChars(path, filePath);
    return result == 0 ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jint JNICALL
Java_com_m64plus_app_Glide64NativeProbe_nativeGlide64GetStateResult(JNIEnv*, jobject) {
    return g_glideStateResult.exchange(0, std::memory_order_acq_rel);
}

extern "C" JNIEXPORT jint JNICALL
Java_com_m64plus_app_Glide64NativeProbe_nativeGlide64GetFrames(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> guard(g_glideSessionMutex);
    return g_glideSession ? g_glideSession->frames.load(std::memory_order_relaxed) : 0;
}

