#include "libretro_vulkan.h"
#include "libretro_vulkan_legacy.h"
#include "libretro_vulkan_new.h"

namespace {
int g_selected_profile = 1;
bool is_new_profile() { return g_selected_profile == 2; }
}

namespace vkfe {

void set_profile(int profileId) {
  const int next = profileId == 2 ? 2 : 1;
  if (next == g_selected_profile) return;
  if (g_selected_profile == 2) {
    vkfe_new::shutdown_public();
  } else {
    vkfe_legacy::shutdown_public();
  }
  g_selected_profile = next;
}

void set_backend(int mode) {
  if (is_new_profile()) vkfe_new::set_backend(mode);
  else vkfe_legacy::set_backend(mode);
}

bool vulkan_requested() {
  return is_new_profile() ? vkfe_new::vulkan_requested()
                           : vkfe_legacy::vulkan_requested();
}

bool is_active() {
  return is_new_profile() ? vkfe_new::is_active() : vkfe_legacy::is_active();
}

bool initialize_surface(ANativeWindow* window) {
  return is_new_profile() && vkfe_new::initialize_surface(window);
}

bool on_negotiation_iface(const void* iface, ANativeWindow* window) {
  return is_new_profile()
      ? vkfe_new::on_negotiation_iface(iface, window)
      : vkfe_legacy::on_negotiation_iface(iface, window);
}

bool get_render_interface(void** out) {
  return is_new_profile() ? vkfe_new::get_render_interface(out)
                          : vkfe_legacy::get_render_interface(out);
}

void context_reset() {
  if (is_new_profile()) vkfe_new::context_reset();
  else vkfe_legacy::context_reset();
}

void context_destroy() {
  if (is_new_profile()) vkfe_new::context_destroy();
  else vkfe_legacy::context_destroy();
}

bool begin_frame() {
  return is_new_profile() ? vkfe_new::begin_frame()
                          : vkfe_legacy::begin_frame();
}

void consume_signal_semaphore() {
  if (is_new_profile()) vkfe_new::consume_signal_semaphore();
  else vkfe_legacy::consume_signal_semaphore();
}

void present(unsigned width, unsigned height) {
  if (is_new_profile()) vkfe_new::present(width, height);
  else vkfe_legacy::present(width, height);
}

void shutdown_public() {
  if (is_new_profile()) vkfe_new::shutdown_public();
  else vkfe_legacy::shutdown_public();
}

} // namespace vkfe
