#pragma once

#include <android/native_window.h>

namespace vkfe_legacy {
void set_backend(int mode);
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
void set_custom_driver(const char* hook_lib_dir, const char* tmp_dir,
                       const char* custom_driver_dir,
                       const char* custom_driver_name, bool adreno_turbo);
void set_freedreno_preset(const char* preset);
void set_vsync(bool enabled);
} // namespace vkfe_legacy
