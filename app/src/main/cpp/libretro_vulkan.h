#pragma once

#include <android/native_window.h>

namespace vkfe {
void set_backend(int mode); // 0 = disabled, 2 = Vulkan
bool vulkan_requested();
bool is_active();
bool on_negotiation_iface(const void* iface, ANativeWindow* window);
bool get_render_interface(void** out);
void context_reset();
void context_destroy();
bool begin_frame();
void consume_signal_semaphore();
void present(unsigned width, unsigned height);
void shutdown_public();
} // namespace vkfe
