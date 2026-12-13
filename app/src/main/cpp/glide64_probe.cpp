function content(value) {
    const iterate =
      typeof value === "string" ? undefined : value?.[iteratorKey];
    if (typeof iterate !== "function") {
      return emitBlock(value);
    }

    // Reuse the method from a potentially stateful getter, with its original
    // receiver. The for-of loop closes the iterator if the host rejects a block.
    const blocks = { [iteratorKey]: () => apply(iterate, value, []) };
    for (const block of blocks) {
      emitBlock(block);
    }
  }

// Persistent Glide64 session. The execute command blocks, so it always runs
// on its own worker; all teardown is serialized after that worker has stopped.
#include <mutex>
#include <memory>
namespace {
using GCoreStartup = int (*)(int, const char*, const char*, void*, void*, void*, void*);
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

void persistentFrameCallback() {
    if (g_glideSession) g_glideSession->frames.fetch_add(1, std::memory_order_relaxed);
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
    auto setWindow = reinterpret_cast<GSetWindow>(dlsym(s->bridge, "setNativeWindow"));
    s->unsetWindow = reinterpret_cast<GVoid>(dlsym(s->bridge, "unsetNativeWindow"));
    s->destroySurface = reinterpret_cast<GVoid>(dlsym(s->bridge, "emuDestroySurface"));
    if (!coreStartup || !s->shutdownCore || !attach || !s->detach || !s->command ||
        !overrideVideo || !setWindow || !s->unsetWindow) {
        dlclose(s->bridge); dlclose(s->core);
        release(); return env->NewStringUTF("Glide64: APIs do Core ou EGL incompletas.");
    }

    overrideVideo();
    setWindow(env, surface);
    int result = coreStartup(0x00020001, config, data, nullptr, nullptr, nullptr, nullptr);
    if (result != 0) {
        s->unsetWindow(); if (s->destroySurface) s->destroySurface();
        dlclose(s->bridge); dlclose(s->core);
        release();
        return env->NewStringUTF(("Glide64 CoreStartup falhou: " + std::to_string(result)).c_str());
    }
    s->coreStarted = true;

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

extern "C" JNIEXPORT void JNICALL
Java_com_m64plus_app_Glide64NativeProbe_nativeGlide64SetPaused(JNIEnv*, jobject, jboolean paused) {
    std::lock_guard<std::mutex> guard(g_glideSessionMutex);
    if (g_glideSession && g_glideSession->command) {
        // Mupen64Plus command 7 is pause and 8 is resume.
        g_glideSession->command(paused ? 7 : 8, 0, nullptr);
    }
}

extern "C" JNIEXPORT jint JNICALL
Java_com_m64plus_app_Glide64NativeProbe_nativeGlide64GetFrames(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> guard(g_glideSessionMutex);
    return g_glideSession ? g_glideSession->frames.load(std::memory_order_relaxed) : 0;
}
