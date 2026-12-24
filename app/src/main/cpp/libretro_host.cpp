#include <jni.h>
#include <android/log.h>
#include <android/native_window_jni.h>
#include <dlfcn.h>
#include <cstdio>
#include <cstdint>
#include <atomic>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <array>
#include <mutex>
#include <string>
#include <vector>
#include <chrono>
#include "libretro.h"
#include "libretro_vulkan.h"

#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "M64plusCore", __VA_ARGS__)
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "M64plusCore", __VA_ARGS__)

namespace {
using set_environment_t = void (*)(retro_environment_t);
using set_video_refresh_t = void (*)(retro_video_refresh_t);
using set_audio_sample_t = void (*)(retro_audio_sample_t);
using set_audio_sample_batch_t = void (*)(retro_audio_sample_batch_t);
using set_input_poll_t = void (*)(retro_input_poll_t);
using set_input_state_t = void (*)(retro_input_state_t);
using init_t = void (*)(void);
using deinit_t = void (*)(void);
using load_game_t = bool (*)(const retro_game_info*);
using unload_game_t = void (*)(void);
using run_t = void (*)(void);
using get_system_av_info_t = void (*)(retro_system_av_info*);
using set_controller_port_device_t = void (*)(unsigned, unsigned);
using api_version_t = unsigned (*)(void);
using serialize_size_t = size_t (*)(void);
using serialize_t = bool (*)(void*, size_t);
using unserialize_t = bool (*)(const void*, size_t);
using set_custom_rdp_enabled_t = void (*)(int);

struct Core {
    void* handle = nullptr;
    set_environment_t set_environment = nullptr;
    set_video_refresh_t set_video_refresh = nullptr;
    set_audio_sample_t set_audio_sample = nullptr;
    set_audio_sample_batch_t set_audio_sample_batch = nullptr;
    set_input_poll_t set_input_poll = nullptr;
    set_input_state_t set_input_state = nullptr;
    init_t init = nullptr;
    deinit_t deinit = nullptr;
    load_game_t load_game = nullptr;
    unload_game_t unload_game = nullptr;
    run_t run = nullptr;
    get_system_av_info_t get_system_av_info = nullptr;
    set_controller_port_device_t set_controller_port_device = nullptr;
    serialize_size_t serialize_size = nullptr;
    serialize_t serialize = nullptr;
    unserialize_t unserialize = nullptr;
    set_custom_rdp_enabled_t set_custom_rdp_enabled = nullptr;
};
Core g_core;
std::mutex g_mutex;
std::string g_last_error = "Aguardando inicialização.";
ANativeWindow* g_window = nullptr;
retro_hw_render_callback g_hw_callback{};
std::string g_system_dir;
std::string g_save_dir;
bool g_game_loaded = false;
std::atomic<uint16_t> g_pad_buttons{0};
std::atomic<int16_t> g_analog_x{0};
std::atomic<int16_t> g_analog_y{0};
std::atomic<unsigned> g_analog_poll_count{0};
std::atomic<unsigned> g_analog_set_count{0};
std::mutex g_audio_mutex;
// Limita a fila a aproximadamente 0,5 s de áudio estéreo em 48 kHz.
constexpr size_t MAX_AUDIO_SAMPLES = 48000;
std::array<int16_t, MAX_AUDIO_SAMPLES> g_audio_queue{};
size_t g_audio_head = 0;
size_t g_audio_size = 0;
std::atomic<int> g_audio_sample_rate{44100};
std::atomic<double> g_frame_rate{60.0};
uint64_t g_perf_frames = 0;
uint64_t g_perf_begin_ns = 0;
uint64_t g_perf_run_ns = 0;
uint64_t g_perf_present_ns = 0;
uint64_t g_perf_begin_max_ns = 0;
uint64_t g_perf_run_max_ns = 0;
uint64_t g_perf_present_max_ns = 0;
uint64_t g_perf_audio_callback_ns = 0;
uint64_t g_perf_audio_callback_max_ns = 0;
uint64_t g_perf_audio_callback_calls = 0;
uint64_t g_perf_video_callback_calls = 0;
uint64_t g_perf_skipped = 0;
bool g_vulkan_ready = false;
bool g_context_reset_done = false;
int g_state_request = 0; // 1 = save, 2 = load
int g_state_result = 0;  // 1 = success, -1 = failure
std::string g_state_path;

void log_message(enum retro_log_level level, const char* format, ...) {
    if (!format) return;
    char buffer[1024];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    __android_log_print(level >= RETRO_LOG_ERROR ? ANDROID_LOG_ERROR : ANDROID_LOG_INFO,
                        "M64plusCore", "%s", buffer);
}

void audio_drop_oldest_pair() {
    if (g_audio_size >= 2) {
        g_audio_head = (g_audio_head + 2) % MAX_AUDIO_SAMPLES;
        g_audio_size -= 2;
    } else {
        g_audio_head = 0;
        g_audio_size = 0;
    }
}

void audio_push_sample(int16_t sample) {
    const size_t tail = (g_audio_head + g_audio_size) % MAX_AUDIO_SAMPLES;
    g_audio_queue[tail] = sample;
    ++g_audio_size;
}

void audio_sample(int16_t left, int16_t right) {
    using Clock = std::chrono::steady_clock;
    const auto callbackStart = Clock::now();
    {
        std::lock_guard<std::mutex> lock(g_audio_mutex);
        if (g_audio_size + 2 > MAX_AUDIO_SAMPLES) audio_drop_oldest_pair();
        audio_push_sample(left);
        audio_push_sample(right);
    }
    const uint64_t elapsedNs = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - callbackStart).count());
    g_perf_audio_callback_ns += elapsedNs;
    ++g_perf_audio_callback_calls;
    g_perf_audio_callback_max_ns = std::max(g_perf_audio_callback_max_ns, elapsedNs);
}

size_t audio_sample_batch(const int16_t* data, size_t frames) {
    if (!data) return 0;
    using Clock = std::chrono::steady_clock;
    const auto callbackStart = Clock::now();
    {
        std::lock_guard<std::mutex> lock(g_audio_mutex);
        const size_t count = frames * 2;
        // Keep stereo channel alignment and retain only the newest samples on overflow.
        const size_t first = count > MAX_AUDIO_SAMPLES ? count - MAX_AUDIO_SAMPLES : 0;
        const size_t incoming = count - first;
        while (g_audio_size + incoming > MAX_AUDIO_SAMPLES) audio_drop_oldest_pair();
        for (size_t i = first; i < count; ++i) audio_push_sample(data[i]);
    }
    const uint64_t elapsedNs = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - callbackStart).count());
    g_perf_audio_callback_ns += elapsedNs;
    ++g_perf_audio_callback_calls;
    g_perf_audio_callback_max_ns = std::max(g_perf_audio_callback_max_ns, elapsedNs);
    return frames;
}
void input_poll() {}
int16_t input_state(unsigned port, unsigned device, unsigned index, unsigned id) {
    if (port != 0) return 0;
    if (device == RETRO_DEVICE_ANALOG && index == RETRO_DEVICE_INDEX_ANALOG_LEFT) {
        const int16_t x = g_analog_x.load(std::memory_order_relaxed);
        const int16_t y = g_analog_y.load(std::memory_order_relaxed);
        if (id == RETRO_DEVICE_ID_ANALOG_X) {
            const unsigned n = g_analog_poll_count.fetch_add(1, std::memory_order_relaxed) + 1;
            if ((n % 300u) == 0u) LOGI("ANALOG_DIAG polls=%u x=%d y=%d", n, x, y);
            return x;
        }
        if (id == RETRO_DEVICE_ID_ANALOG_Y) return y;
        return 0;
    }
    if (device != RETRO_DEVICE_JOYPAD) return 0;
    const uint16_t buttons = g_pad_buttons.load(std::memory_order_relaxed);
    if (id == RETRO_DEVICE_ID_JOYPAD_MASK) return static_cast<int16_t>(buttons);
    if (id >= 16) return 0;
    return (buttons & (static_cast<uint16_t>(1u) << id)) ? 1 : 0;
}

void video_refresh(const void* data, unsigned width, unsigned height, size_t) {
    static std::atomic<unsigned> refresh_count{0};
    const unsigned refresh_n = refresh_count.fetch_add(1, std::memory_order_relaxed) + 1;
    if (refresh_n <= 5 || (refresh_n % 300u) == 0u)
        LOGI("VIDEO_REFRESH n=%u data=%p size=%ux%u vulkan_active=%d", refresh_n, data, width, height, vkfe::is_active() ? 1 : 0);
    if (!vkfe::is_active()) return;
    if (width == 0 || height == 0 || data == nullptr) {
        vkfe::consume_signal_semaphore();
        return;
    }
    if (data == RETRO_HW_FRAME_BUFFER_VALID) {
        using Clock = std::chrono::steady_clock;
        const auto presentStart = Clock::now();
        vkfe::present(width, height);
        const auto presentEnd = Clock::now();
        const uint64_t presentNs = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(presentEnd - presentStart).count());
        g_perf_present_ns += presentNs;
        ++g_perf_video_callback_calls;
        g_perf_present_max_ns = std::max(g_perf_present_max_ns, presentNs);
    }
}

bool environment(unsigned command, void* data) {
    switch (command) {
        case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
            if (!data) return false;
            *static_cast<const char**>(data) = g_system_dir.c_str();
            return true;
        case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
            if (!data) return false;
            *static_cast<const char**>(data) = g_save_dir.c_str();
            return true;
        case RETRO_ENVIRONMENT_GET_LOG_INTERFACE: {
            if (!data) return false;
            auto* cb = static_cast<retro_log_callback*>(data);
            cb->log = log_message;
            return true;
        }
        case RETRO_ENVIRONMENT_SET_HW_RENDER: {
            auto* cb = static_cast<retro_hw_render_callback*>(data);
            if (!cb) {
                LOGE("Novo Vulkan: SET_HW_RENDER recebeu callback nulo.");
                return false;
            }
            const bool requested = vkfe::vulkan_requested();
            LOGI("Novo Vulkan: SET_HW_RENDER context_type=%d probe_ready=%s.",
                 static_cast<int>(cb->context_type), requested ? "sim" : "nao");
            if (cb->context_type != RETRO_HW_CONTEXT_VULKAN || !requested) {
                LOGE("Novo Vulkan: recusou SET_HW_RENDER por API ou backend nao pronto.");
                return false;
            }
            g_hw_callback = *cb;
            cb->get_current_framebuffer = nullptr;
            cb->get_proc_address = nullptr;
            cb->depth = false;
            cb->stencil = false;
            cb->bottom_left_origin = false;
            cb->version_major = 1;
            cb->version_minor = 0;
            cb->cache_context = false;
            cb->debug_context = false;
            return true;
        }
        case RETRO_ENVIRONMENT_SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE: {
            LOGI("Novo Vulkan: core solicitou SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE; surface=%s.",
                 g_window ? "valida" : "nula");
            const bool ok = data && g_window && vkfe::on_negotiation_iface(data, g_window);
            LOGI("Novo Vulkan: resultado da negociacao=%s.", ok ? "OK" : "NAO SUPORTADA");
            return ok;
        }
        case RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE: {
            const bool ok = data && vkfe::get_render_interface(reinterpret_cast<void**>(data));
            LOGI("Novo Vulkan: GET_HW_RENDER_INTERFACE resultado=%s.", ok ? "OK" : "NAO DISPONIVEL");
            return ok;
        }
        case RETRO_ENVIRONMENT_GET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_SUPPORT: {
            struct NegotiationSupport { int interface_type; unsigned interface_version; };
            auto* support = static_cast<NegotiationSupport*>(data);
            if (!support) return false;
            support->interface_type = RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_VULKAN;
            support->interface_version = 2;
            return true;
        }
        case RETRO_ENVIRONMENT_GET_VARIABLE: {
            auto* variable = static_cast<retro_variable*>(data);
            if (!variable || !variable->key) return false;
            if (std::strcmp(variable->key, "mupen64plus-rdp-plugin") == 0) {
                variable->value = "parallel";
                return true;
            }
            if (std::strcmp(variable->key, "mupen64plus-alt-map") == 0) {
                variable->value = "True";
                return true;
            }
            // O core depende destes valores para converter o analógico N64.
            // Sem eles, astick_sensitivity fica zero e o eixo é sempre zerado.
            if (std::strcmp(variable->key, "mupen64plus-astick-deadzone") == 0) {
                variable->value = "15";
                return true;
            }
            if (std::strcmp(variable->key, "mupen64plus-astick-sensitivity") == 0) {
                variable->value = "100";
                return true;
            }
            if (std::strcmp(variable->key, "mupen64plus-r-cbutton") == 0) {
                variable->value = "C1";
                return true;
            }
            if (std::strcmp(variable->key, "mupen64plus-l-cbutton") == 0) {
                variable->value = "C2";
                return true;
            }
            if (std::strcmp(variable->key, "mupen64plus-d-cbutton") == 0) {
                variable->value = "C3";
                return true;
            }
            if (std::strcmp(variable->key, "mupen64plus-u-cbutton") == 0) {
                variable->value = "C4";
                return true;
            }
            // Prioriza o backend ARM64 recompilador dinâmico e RSP HLE.
            // Desativa a sincronização RDP estrita, que pode bloquear a CPU
            // esperando a fila Vulkan em jogos que não exigem framebuffer síncrono.
            if (std::strcmp(variable->key, "mupen64plus-cpucore") == 0) {
                variable->value = "dynamic_recompiler";
                return true;
            }
            if (std::strcmp(variable->key, "mupen64plus-rsp-plugin") == 0) {
                variable->value = "hle";
                return true;
            }
            if (std::strcmp(variable->key, "mupen64plus-parallel-rdp-synchronous") == 0) {
                variable->value = "False";
                return true;
            }
            // Perfil "Glide64-Accurate (Vulkan)": reproduz no ParaLLEl-RDP
            // as escolhas gerais compatíveis com Vulkan. Não é o plugin Glide64mk2.
            // Mantém resolução nativa e desliga filtros/SSAA para priorizar fluidez.
            if (std::strcmp(variable->key, "mupen64plus-parallel-rdp-upscaling") == 0) {
                variable->value = "1x";
                return true;
            }
            if (std::strcmp(variable->key, "mupen64plus-parallel-rdp-super-sampled-read-back") == 0 ||
                std::strcmp(variable->key, "mupen64plus-parallel-rdp-super-sampled-read-back-dither") == 0 ||
                std::strcmp(variable->key, "mupen64plus-parallel-rdp-vi-aa") == 0 ||
                std::strcmp(variable->key, "mupen64plus-parallel-rdp-vi-bilinear") == 0 ||
                std::strcmp(variable->key, "mupen64plus-parallel-rdp-dither-filter") == 0 ||
                std::strcmp(variable->key, "mupen64plus-parallel-rdp-divot-filter") == 0 ||
                std::strcmp(variable->key, "mupen64plus-parallel-rdp-gamma-dither") == 0) {
                variable->value = "False";
                return true;
            }
            if (std::strcmp(variable->key, "mupen64plus-parallel-rdp-downscaling") == 0) {
                variable->value = "disable";
                return true;
            }
            return false;
        }
        case RETRO_ENVIRONMENT_SET_VARIABLES:
        case RETRO_ENVIRONMENT_SET_CORE_OPTIONS:
        case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_INTL:
        case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2:
        case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL:
        case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_UPDATE_DISPLAY_CALLBACK:
        case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME:
        case RETRO_ENVIRONMENT_SET_PERFORMANCE_LEVEL:
        case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
            return true;
        case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
            if (data) *static_cast<unsigned*>(data) = 2;
            return data != nullptr;
        case RETRO_ENVIRONMENT_GET_CAN_DUPE:
            if (data) *static_cast<bool*>(data) = true;
            return data != nullptr;
        case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS:
            return true;
        case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
            return true;
        case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
            if (data) *static_cast<bool*>(data) = false;
            return data != nullptr;
        case RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE:
            if (data) *static_cast<int*>(data) = RETRO_AV_ENABLE_VIDEO | RETRO_AV_ENABLE_AUDIO;
            return data != nullptr;
        case RETRO_ENVIRONMENT_GET_JIT_CAPABLE:
            if (data) *static_cast<bool*>(data) = false;
            return data != nullptr;
        default:
            return false;
    }
}

template <typename T>
bool load_symbol(T& target, const char* name) {
    target = reinterpret_cast<T>(dlsym(g_core.handle, name));
    if (!target) LOGE("Símbolo ausente: %s", name);
    return target != nullptr;
}

}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_m64plus_app_LibretroBridge_nativeStart(
    JNIEnv* env, jobject, jobject surface, jint profileId, jstring corePath, jstring romPath,
    jstring systemDir, jstring saveDir) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_last_error = "Preparando núcleo...";
    if (!env || !surface || !corePath || !romPath || !systemDir || !saveDir) { g_last_error = "Parâmetros inválidos ao iniciar o núcleo."; return JNI_FALSE; }
    if (g_core.handle) {
        void* old = g_core.handle;
        if (g_game_loaded && g_core.unload_game) g_core.unload_game();
        g_game_loaded = false;
        if (g_core.deinit) g_core.deinit();
        if (g_context_reset_done && g_hw_callback.context_destroy) g_hw_callback.context_destroy();
        g_context_reset_done = false;
        // The optional Vulkan cleanup callback belongs to the core library.
        // Tear down Vulkan while that library is still loaded.
        vkfe::shutdown_public();
        g_core = Core{};
        dlclose(old);
    }
    if (g_window) { ANativeWindow_release(g_window); g_window = nullptr; }
    g_hw_callback = retro_hw_render_callback{};
    g_vulkan_ready = false;
    g_context_reset_done = false;
    g_state_request = 0;
    g_state_result = 0;
    g_state_path.clear();
    g_audio_sample_rate.store(44100, std::memory_order_relaxed);
    g_pad_buttons.store(0, std::memory_order_relaxed);
    g_analog_x.store(0, std::memory_order_relaxed);
    g_analog_y.store(0, std::memory_order_relaxed);
    g_analog_poll_count.store(0, std::memory_order_relaxed);
    g_analog_set_count.store(0, std::memory_order_relaxed);
    { std::lock_guard<std::mutex> audio_lock(g_audio_mutex); g_audio_head = 0; g_audio_size = 0; }
    g_window = ANativeWindow_fromSurface(env, surface);
    if (!g_window) { g_last_error = "Não foi possível criar a superfície gráfica Android."; return JNI_FALSE; }

    LOGI("BOOT nativeStart: profileId=%d window=%p", profileId, static_cast<void*>(g_window));
    const char* core = env->GetStringUTFChars(corePath, nullptr);
    const char* rom = env->GetStringUTFChars(romPath, nullptr);
    const char* sys = env->GetStringUTFChars(systemDir, nullptr);
    const char* saves = env->GetStringUTFChars(saveDir, nullptr);
    if (!core || !rom || !sys || !saves) {
        g_last_error = "Não foi possível ler os caminhos do núcleo ou da ROM.";
        if (core) env->ReleaseStringUTFChars(corePath, core);
        if (rom) env->ReleaseStringUTFChars(romPath, rom);
        if (sys) env->ReleaseStringUTFChars(systemDir, sys);
        if (saves) env->ReleaseStringUTFChars(saveDir, saves);
        return JNI_FALSE;
    }
    std::string core_file(core), rom_file(rom);
    g_system_dir = sys;
    g_save_dir = saves;
    env->ReleaseStringUTFChars(corePath, core);
    env->ReleaseStringUTFChars(romPath, rom);
    env->ReleaseStringUTFChars(systemDir, sys);
    env->ReleaseStringUTFChars(saveDir, saves);

    FILE* file = std::fopen(rom_file.c_str(), "rb");
    if (!file) { g_last_error = "Não foi possível abrir a ROM temporária."; LOGE("Não foi possível abrir a ROM"); return JNI_FALSE; }
    std::fseek(file, 0, SEEK_END);
    long length = std::ftell(file);
    std::rewind(file);
    if (length <= 0 || length > 128 * 1024 * 1024) { std::fclose(file); g_last_error = "Tamanho da ROM inválido."; return JNI_FALSE; }
    std::vector<uint8_t> rom_data(static_cast<size_t>(length));
    const size_t read = std::fread(rom_data.data(), 1, rom_data.size(), file);
    std::fclose(file);
    if (read != rom_data.size()) { g_last_error = "Falha ao ler todos os dados da ROM."; return JNI_FALSE; }

    LOGI("BOOT ROM lida: bytes=%zu core=%s", rom_data.size(), core_file.c_str());
    LOGI("BOOT antes de dlopen core");
    g_core.handle = dlopen(core_file.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!g_core.handle) {
        const char* load_error = dlerror();
        g_last_error = std::string("Falha ao carregar o núcleo: ") + (load_error ? load_error : "erro do linker Android sem detalhes");
        LOGE("dlopen core (%s): %s", core_file.c_str(), load_error ? load_error : "erro desconhecido");
        return JNI_FALSE;
    }
#define LOAD(name) do { LOGI("BOOT antes do simbolo retro_" #name); if (!load_symbol(g_core.name, "retro_" #name)) { g_last_error = "Símbolo obrigatório do núcleo ausente: retro_" #name; LOGE("BOOT simbolo ausente: retro_" #name); void* h=g_core.handle; g_core=Core{}; dlclose(h); return JNI_FALSE; } LOGI("BOOT simbolo OK: retro_" #name); } while (0)
    LOGI("BOOT depois de dlopen core: handle=%p", g_core.handle);
    LOAD(set_environment);
    LOAD(set_video_refresh);
    LOAD(set_audio_sample);
    LOAD(set_audio_sample_batch);
    LOAD(set_input_poll);
    LOAD(set_input_state);
    LOAD(init);
    LOAD(deinit);
    LOAD(load_game);
    LOAD(unload_game);
    LOAD(run);
    LOAD(get_system_av_info);
    LOAD(serialize_size);
    LOAD(serialize);
    LOAD(unserialize);
#undef LOAD
    // Select RetroPad + analog stick on player 1; digital buttons remain available.
    load_symbol(g_core.set_controller_port_device, "retro_set_controller_port_device");
    g_core.set_custom_rdp_enabled = reinterpret_cast<set_custom_rdp_enabled_t>(
        dlsym(g_core.handle, "plugin_set_custom_rdp_enabled"));
    if (profileId == 2 && !g_core.set_custom_rdp_enabled) {
        // This hook is optional: the reference RDP remains the active renderer.
        // Do not abort core startup when a build omits the experimental adapter.
        LOGI("Novo Vulkan: hook RDP autoral ausente; continuando com RDP de referencia.");
    }

    LOGI("BOOT core carregado e simbolos resolvidos; configurando callbacks.");
    g_core.set_environment(environment);
    g_core.set_video_refresh(video_refresh);
    g_core.set_audio_sample(audio_sample);
    g_core.set_audio_sample_batch(audio_sample_batch);
    g_core.set_input_poll(input_poll);
    g_core.set_input_state(input_state);
    vkfe::set_profile(profileId);
    vkfe::set_backend(2);
    // Confirm that the Android window exists. VkInstance/VkDevice/swapchain
    // are established later by the core's Vulkan context negotiation.
    bool new_surface_bootstrap_ok = true;
    if (profileId == 2) {
        new_surface_bootstrap_ok = vkfe::initialize_surface(g_window);
        LOGI("Novo Vulkan: janela Android disponivel para negociacao=%s",
             new_surface_bootstrap_ok ? "SIM" : "NAO");
    }
    g_vulkan_ready = vkfe::vulkan_requested();
    LOGI("BOOT Vulkan probe: ready=%d backend=%d", g_vulkan_ready ? 1 : 0, profileId);
    if (!g_vulkan_ready) {
        g_last_error = profileId == 2
            ? (new_surface_bootstrap_ok
                ? "Novo Vulkan: teste inicial do backend falhou; consulte os Logs."
                : "Novo Vulkan: janela Android indisponivel para negociacao.")
            : "Vulkan indisponível: falhou o teste básico de Vulkan/Swapchain.";
        LOGE("Vulkan ainda nao esta pronto para iniciar o jogo");
        void* h = g_core.handle;
        g_core = Core{};
        dlclose(h);
        vkfe::shutdown_public();
        return JNI_FALSE;
    }
    if (g_core.set_custom_rdp_enabled) {
        // The original RDP path currently decodes commands but does not yet
        // rasterize into a color framebuffer. Keep it disabled until that
        // output stage exists; this lets the Vulkan profile validate real
        // game frames through the reference RDP instead of presenting black.
        g_core.set_custom_rdp_enabled(0);
        if (profileId == 2)
            LOGI("Novo Vulkan: RDP autoral ainda sem framebuffer; usando RDP de referencia para validar apresentacao.");
    }
    LOGI("BOOT antes de retro_init");
    g_core.init();
    LOGI("BOOT depois de retro_init");
    if (g_core.set_controller_port_device) {
        g_core.set_controller_port_device(0, RETRO_DEVICE_JOYPAD);
        LOGI("Controle do jogador 1 configurado como RETRO_DEVICE_JOYPAD (eixos LX/LY ativos)");
    } else {
        LOGE("Núcleo não exporta retro_set_controller_port_device; usando controle padrão");
    }

    retro_game_info game{};
    game.path = rom_file.c_str();
    game.data = rom_data.data();
    game.size = rom_data.size();
    LOGI("BOOT antes de retro_load_game");
    if (!g_core.load_game(&game)) {
        g_last_error = "O núcleo recusou a ROM ao iniciar ParaLLEl-RDP. Falha possível na negociação Vulkan ou em recurso exigido pela GPU.";
        LOGE("retro_load_game falhou; confira suporte Vulkan/ParaLLEl-RDP");
        g_core.deinit();
        if (g_context_reset_done && g_hw_callback.context_destroy) g_hw_callback.context_destroy();
        g_context_reset_done = false;
        // Keep the core loaded while its optional Vulkan cleanup callback runs; the frontend destroys VkDevice.
        vkfe::shutdown_public();
        void* h = g_core.handle;
        g_core = Core{};
        dlclose(h);
        return JNI_FALSE;
    }
    LOGI("BOOT retro_load_game retornou true");
    g_game_loaded = true;
    retro_system_av_info av_info{};
    g_core.get_system_av_info(&av_info);
    if (av_info.timing.sample_rate >= 22050.0 && av_info.timing.sample_rate <= 96000.0)
        g_audio_sample_rate.store(static_cast<int>(av_info.timing.sample_rate + 0.5), std::memory_order_relaxed);
    if (av_info.timing.fps >= 45.0 && av_info.timing.fps <= 65.0)
        g_frame_rate.store(av_info.timing.fps, std::memory_order_relaxed);
    else
        g_frame_rate.store(60.0, std::memory_order_relaxed);
    if (!vkfe::is_active() || !g_hw_callback.context_reset) {
        g_last_error = "A ROM foi carregada, mas a negociação do contexto Vulkan não foi concluída.";
        LOGE("Frontend Vulkan não concluiu a negociação do contexto.");
        g_core.unload_game();
        g_game_loaded = false;
        g_core.deinit();
        if (g_context_reset_done && g_hw_callback.context_destroy) g_hw_callback.context_destroy();
        g_context_reset_done = false;
        // Keep the core loaded while its optional Vulkan cleanup callback runs; the frontend destroys VkDevice.
        vkfe::shutdown_public();
        void* h = g_core.handle;
        g_core = Core{};
        dlclose(h);
        return JNI_FALSE;
    }
    // O core inicializa o ParaLLEl-RDP no callback context_reset após a ROM
    // estar carregada e a interface Vulkan já estar disponível.
    LOGI("BOOT antes de context_reset");
    g_hw_callback.context_reset();
    LOGI("BOOT depois de context_reset");
    g_context_reset_done = true;
    g_last_error = "Núcleo iniciado com sucesso.";
    LOGI("Perfil Vulkan ativo: RDP de referencia, Dynarec, RSP HLE, frameskip=0, escala=1x, SSAA=off, filtros VI=off (%ux%u)",
         av_info.geometry.base_width, av_info.geometry.base_height);
    return JNI_TRUE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_m64plus_app_LibretroBridge_nativeRunFrame(JNIEnv*, jobject) {
    using Clock = std::chrono::steady_clock;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_game_loaded || !g_core.run) return;
    if (g_state_request != 0) {
        bool ok = false;
        if (g_state_request == 1) {
            const size_t stateSize = g_core.serialize_size ? g_core.serialize_size() : 0;
            if (stateSize > 0 && stateSize <= 64u * 1024u * 1024u) {
                std::vector<uint8_t> state(stateSize);
                if (g_core.serialize(state.data(), state.size())) {
                    const std::string tempPath = g_state_path + ".tmp";
                    FILE* out = std::fopen(tempPath.c_str(), "wb");
                    if (out) {
                        const size_t written = std::fwrite(state.data(), 1, state.size(), out);
                        const bool flushed = std::fflush(out) == 0;
                        std::fclose(out);
                        if (written == state.size() && flushed && std::rename(tempPath.c_str(), g_state_path.c_str()) == 0) ok = true;
                        else std::remove(tempPath.c_str());
                    }
                }
            }
        } else if (g_state_request == 2) {
            FILE* in = std::fopen(g_state_path.c_str(), "rb");
            if (in) {
                std::fseek(in, 0, SEEK_END);
                const long length = std::ftell(in);
                std::rewind(in);
                if (length > 0 && length <= 64 * 1024 * 1024) {
                    std::vector<uint8_t> state(static_cast<size_t>(length));
                    const size_t read = std::fread(state.data(), 1, state.size(), in);
                    if (read == state.size()) ok = g_core.unserialize(state.data(), state.size());
                }
                std::fclose(in);
            }
        }
        g_state_result = ok ? 1 : -1;
        g_state_request = 0;
        g_state_path.clear();
    }
    const auto beginStart = Clock::now();
    if (vkfe::is_active() && !vkfe::begin_frame()) {
        ++g_perf_skipped;
        return;
    }
    const auto runStart = Clock::now();
    g_core.run();
    const auto finished = Clock::now();
    const uint64_t beginNs = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(runStart - beginStart).count());
    const uint64_t runNs = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(finished - runStart).count());
    ++g_perf_frames;
    g_perf_begin_ns += beginNs;
    g_perf_run_ns += runNs;
    g_perf_begin_max_ns = std::max(g_perf_begin_max_ns, beginNs);
    g_perf_run_max_ns = std::max(g_perf_run_max_ns, runNs);
    if (g_perf_frames >= 300) {
        size_t queuedSamples = 0;
        {
            std::lock_guard<std::mutex> audioLock(g_audio_mutex);
            queuedSamples = g_audio_size;
        }
        const double frameCount = static_cast<double>(g_perf_frames);
        const double coreOtherNs = static_cast<double>(g_perf_run_ns) -
            static_cast<double>(g_perf_present_ns) -
            static_cast<double>(g_perf_audio_callback_ns);
        LOGI("PERF_NATIVE frames=%llu begin_avg_ms=%.3f begin_max_ms=%.3f core_avg_ms=%.3f core_other_avg_ms=%.3f core_max_ms=%.3f present_avg_ms=%.3f present_calls=%llu present_max_ms=%.3f audio_cb_avg_ms=%.4f audio_cb_calls=%llu audio_cb_max_ms=%.3f skipped=%llu audio_queued_ms=%.1f",
             static_cast<unsigned long long>(g_perf_frames),
             (g_perf_begin_ns / frameCount) / 1000000.0,
             g_perf_begin_max_ns / 1000000.0,
             (g_perf_run_ns / frameCount) / 1000000.0,
             (coreOtherNs / frameCount) / 1000000.0,
             g_perf_run_max_ns / 1000000.0,
             (g_perf_present_ns / frameCount) / 1000000.0,
             static_cast<unsigned long long>(g_perf_video_callback_calls),
             g_perf_present_max_ns / 1000000.0,
             g_perf_audio_callback_calls
                 ? (g_perf_audio_callback_ns / static_cast<double>(g_perf_audio_callback_calls)) / 1000000.0
                 : 0.0,
             static_cast<unsigned long long>(g_perf_audio_callback_calls),
             g_perf_audio_callback_max_ns / 1000000.0,
             static_cast<unsigned long long>(g_perf_skipped),
             (queuedSamples / 2.0) / static_cast<double>(g_audio_sample_rate.load(std::memory_order_relaxed)) * 1000.0);
        g_perf_frames = g_perf_begin_ns = g_perf_run_ns = g_perf_present_ns = 0;
        g_perf_audio_callback_ns = g_perf_audio_callback_max_ns = 0;
        g_perf_audio_callback_calls = g_perf_video_callback_calls = 0;
        g_perf_begin_max_ns = g_perf_run_max_ns = g_perf_present_max_ns = g_perf_skipped = 0;
    }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_m64plus_app_LibretroBridge_nativeRequestSaveState(JNIEnv* env, jobject, jstring path) {
    if (!env || !path) return JNI_FALSE;
    const char* value = env->GetStringUTFChars(path, nullptr);
    if (!value) return JNI_FALSE;
    std::lock_guard<std::mutex> lock(g_mutex);
    const bool accepted = g_game_loaded && g_state_request == 0;
    if (accepted) { g_state_path = value; g_state_request = 1; g_state_result = 0; }
    env->ReleaseStringUTFChars(path, value);
    return accepted ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_m64plus_app_LibretroBridge_nativeRequestLoadState(JNIEnv* env, jobject, jstring path) {
    if (!env || !path) return JNI_FALSE;
    const char* value = env->GetStringUTFChars(path, nullptr);
    if (!value) return JNI_FALSE;
    std::lock_guard<std::mutex> lock(g_mutex);
    const bool accepted = g_game_loaded && g_state_request == 0;
    if (accepted) { g_state_path = value; g_state_request = 2; g_state_result = 0; }
    env->ReleaseStringUTFChars(path, value);
    return accepted ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jint JNICALL
Java_com_m64plus_app_LibretroBridge_nativeGetStateResult(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lock(g_mutex);
    const int result = g_state_result;
    g_state_result = 0;
    return result;
}

extern "C" JNIEXPORT void JNICALL
Java_com_m64plus_app_LibretroBridge_nativeStop(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_core.handle) {
        void* h = g_core.handle;
        if (g_game_loaded && g_core.unload_game) g_core.unload_game();
        g_game_loaded = false;
        if (g_core.deinit) g_core.deinit();
        if (g_context_reset_done && g_hw_callback.context_destroy) g_hw_callback.context_destroy();
        g_context_reset_done = false;
        // The optional core cleanup callback must run before dlclose.
        vkfe::shutdown_public();
        g_core = Core{};
        dlclose(h);
    } else {
        vkfe::shutdown_public();
    }
    g_pad_buttons.store(0, std::memory_order_relaxed);
    g_analog_x.store(0, std::memory_order_relaxed);
    g_analog_y.store(0, std::memory_order_relaxed);
    { std::lock_guard<std::mutex> audio_lock(g_audio_mutex); g_audio_head = 0; g_audio_size = 0; }
    if (g_window) { ANativeWindow_release(g_window); g_window = nullptr; }
    g_vulkan_ready = false;
    g_context_reset_done = false;
    g_state_request = 0;
    g_state_result = 0;
    g_state_path.clear();
    g_audio_sample_rate.store(44100, std::memory_order_relaxed);
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_m64plus_app_LibretroBridge_nativeGetLastError(JNIEnv* env, jobject) {
    std::lock_guard<std::mutex> lock(g_mutex);
    return env->NewStringUTF(g_last_error.c_str());
}

extern "C" JNIEXPORT jint JNICALL
Java_com_m64plus_app_LibretroBridge_nativeGetAudioSampleRate(JNIEnv*, jobject) {
    return static_cast<jint>(g_audio_sample_rate.load(std::memory_order_relaxed));
}

extern "C" JNIEXPORT void JNICALL
Java_com_m64plus_app_LibretroBridge_nativeSetButton(
    JNIEnv*, jobject, jint buttonId, jboolean pressed) {
    if (buttonId < 0 || buttonId >= 16) return;
    const uint16_t mask = static_cast<uint16_t>(1u << buttonId);
    if (pressed == JNI_TRUE)
        g_pad_buttons.fetch_or(mask, std::memory_order_relaxed);
    else
        g_pad_buttons.fetch_and(static_cast<uint16_t>(~mask), std::memory_order_relaxed);
}

extern "C" JNIEXPORT void JNICALL
Java_com_m64plus_app_LibretroBridge_nativeSetAnalog(
    JNIEnv*, jobject, jint axis, jint value) {
    const int16_t clamped = static_cast<int16_t>(std::clamp(value, -32768, 32767));
    if (axis == 0) g_analog_x.store(clamped, std::memory_order_relaxed);
    else if (axis == 1) g_analog_y.store(clamped, std::memory_order_relaxed);
    else return;
    const unsigned n = g_analog_set_count.fetch_add(1, std::memory_order_relaxed) + 1;
    if ((n % 20u) == 0u) LOGI("ANALOG_SET calls=%u axis=%d value=%d current_x=%d current_y=%d", n, axis, clamped, g_analog_x.load(std::memory_order_relaxed), g_analog_y.load(std::memory_order_relaxed));
}

extern "C" JNIEXPORT jshortArray JNICALL
Java_com_m64plus_app_LibretroBridge_nativeDrainAudioBuffer(
    JNIEnv* env, jobject, jint maxSamples) {
    if (!env || maxSamples <= 0) return env ? env->NewShortArray(0) : nullptr;
    std::vector<int16_t> samples;
    {
        std::lock_guard<std::mutex> lock(g_audio_mutex);
        const size_t requested = std::min(static_cast<size_t>(maxSamples), g_audio_size);
        // Drain complete stereo frames only; never split a left/right pair.
        const size_t count = requested & ~static_cast<size_t>(1);
        samples.resize(count);
        for (size_t i = 0; i < count; ++i) {
            samples[i] = g_audio_queue[g_audio_head];
            g_audio_head = (g_audio_head + 1) % MAX_AUDIO_SAMPLES;
        }
        g_audio_size -= count;
        if (g_audio_size == 0) g_audio_head = 0;
    }
    jshortArray result = env->NewShortArray(static_cast<jsize>(samples.size()));
    if (result && !samples.empty())
        env->SetShortArrayRegion(result, 0, static_cast<jsize>(samples.size()),
                                 reinterpret_cast<const jshort*>(samples.data()));
    return result;
}

extern "C" JNIEXPORT jdouble JNICALL
Java_com_m64plus_app_LibretroBridge_nativeGetFrameRate(JNIEnv*, jobject) {
    return g_frame_rate.load(std::memory_order_relaxed);
}
