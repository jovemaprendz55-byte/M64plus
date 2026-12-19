#include "libretro_vulkan_new.h"

#include <android/log.h>
#include <atomic>

namespace {
std::atomic<bool> g_requested{false};
constexpr const char* kTag = "m64plus-vulkan-new";
}

namespace vkfe_new {

void set_backend(int mode) {
  g_requested.store(mode == 2, std::memory_order_release);
  if (mode == 2) {
    __android_log_print(
        ANDROID_LOG_INFO, kTag,
        "Novo Vulkan zerado: backend independente reservado; renderer ainda nao implementado.");
  }
}

bool vulkan_requested() {
  // Fail closed: never fall through to the legacy Vulkan implementation.
  return false;
}

bool is_active() { return false; }

bool on_negotiation_iface(const void*, ANativeWindow*) { return false; }

bool get_render_interface(void** out) {
  if (out) *out = nullptr;
  return false;
}

void context_reset() {}
void context_destroy() {}
bool begin_frame() { return false; }
void consume_signal_semaphore() {}
void present(unsigned, unsigned) {}

void shutdown_public() {
  g_requested.store(false, std::memory_order_release);
}

} // namespace vkfe_new
