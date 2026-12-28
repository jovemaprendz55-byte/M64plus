#pragma once

#include <android/native_window.h>

namespace vkfe_new {
// New-profile adapter. Vulkan context negotiation and frame transport are
// temporarily shared with the proven frontend; the independent RDP renderer
// remains separate and must not create a competing VkDevice.
void set_backend(int mode);
bool vulkan_requested();
bool is_active();
bool initialize_surface(ANativeWindow* window);
bool on_negotiation_iface(const void* iface, ANativeWindow* window);
bool get_render_interface(void** out);
void context_reset();
void context_destroy();
bool begin_frame();
void consume_signal_semaphore();
void present(unsigned width, unsigned height);
void shutdown_public();
} // namespace vkfe_new
