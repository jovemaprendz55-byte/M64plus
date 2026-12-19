#include "libretro_vulkan_new.h"

#include <android/log.h>
#include <atomic>
#include <dlfcn.h>
#include <mutex>
#include <string>
#include <vector>
#include <vulkan/vulkan.h>

namespace {
constexpr const char* kTag = "m64plus-vulkan-new";

struct VulkanBootstrap {
  void* loader = nullptr;
  PFN_vkGetInstanceProcAddr get_proc = nullptr;
  PFN_vkDestroyInstance destroy_instance = nullptr;
  PFN_vkEnumeratePhysicalDevices enumerate_physical_devices = nullptr;
  PFN_vkGetPhysicalDeviceProperties get_physical_device_properties = nullptr;
  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice physical_device = VK_NULL_HANDLE;
  std::string device_name;
  uint32_t api_version = VK_API_VERSION_1_0;
  bool ready = false;
};

std::mutex g_mutex;
VulkanBootstrap g_vk;
std::atomic<bool> g_requested{false};

void log_error(const char* message, VkResult result = VK_SUCCESS) {
  if (result == VK_SUCCESS) {
    __android_log_print(ANDROID_LOG_ERROR, kTag, "%s", message);
  } else {
    __android_log_print(ANDROID_LOG_ERROR, kTag, "%s (VkResult=%d)",
                        message, static_cast<int>(result));
  }
}

template <typename T>
T load_instance_function(PFN_vkGetInstanceProcAddr get_proc,
                         VkInstance instance, const char* name) {
  return reinterpret_cast<T>(get_proc(instance, name));
}

void shutdown_bootstrap_locked() {
  if (g_vk.instance != VK_NULL_HANDLE && g_vk.destroy_instance) {
    g_vk.destroy_instance(g_vk.instance, nullptr);
  }
  g_vk.instance = VK_NULL_HANDLE;
  g_vk.physical_device = VK_NULL_HANDLE;
  g_vk.device_name.clear();
  g_vk.ready = false;
  g_vk.destroy_instance = nullptr;
  g_vk.enumerate_physical_devices = nullptr;
  g_vk.get_physical_device_properties = nullptr;
  if (g_vk.loader) dlclose(g_vk.loader);
  g_vk.loader = nullptr;
  g_vk.get_proc = nullptr;
}

bool initialize_bootstrap_locked() {
  if (g_vk.ready) return true;
  shutdown_bootstrap_locked();

  g_vk.loader = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
  if (!g_vk.loader) {
    log_error("Nao foi possivel carregar libvulkan.so.");
    return false;
  }

  g_vk.get_proc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
      dlsym(g_vk.loader, "vkGetInstanceProcAddr"));
  if (!g_vk.get_proc) {
    log_error("vkGetInstanceProcAddr nao esta disponivel.");
    shutdown_bootstrap_locked();
    return false;
  }

  const auto create_instance = load_instance_function<PFN_vkCreateInstance>(
      g_vk.get_proc, VK_NULL_HANDLE, "vkCreateInstance");
  if (!create_instance) {
    log_error("vkCreateInstance nao esta disponivel.");
    shutdown_bootstrap_locked();
    return false;
  }

  VkApplicationInfo app{};
  app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  app.pApplicationName = "M64plus Novo Vulkan";
  app.applicationVersion = 1;
  app.pEngineName = "M64plus Independent Renderer";
  app.engineVersion = 1;
  app.apiVersion = VK_API_VERSION_1_0;

  VkInstanceCreateInfo create_info{};
  create_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  create_info.pApplicationInfo = &app;

  const VkResult create_result =
      create_instance(&create_info, nullptr, &g_vk.instance);
  if (create_result != VK_SUCCESS || g_vk.instance == VK_NULL_HANDLE) {
    log_error("Falha ao criar a instancia Vulkan independente.", create_result);
    shutdown_bootstrap_locked();
    return false;
  }

  g_vk.destroy_instance =
      load_instance_function<PFN_vkDestroyInstance>(
          g_vk.get_proc, g_vk.instance, "vkDestroyInstance");
  g_vk.enumerate_physical_devices =
      load_instance_function<PFN_vkEnumeratePhysicalDevices>(
          g_vk.get_proc, g_vk.instance, "vkEnumeratePhysicalDevices");
  g_vk.get_physical_device_properties =
      load_instance_function<PFN_vkGetPhysicalDeviceProperties>(
          g_vk.get_proc, g_vk.instance, "vkGetPhysicalDeviceProperties");

  if (!g_vk.destroy_instance || !g_vk.enumerate_physical_devices ||
      !g_vk.get_physical_device_properties) {
    log_error("Funcoes basicas de descoberta Vulkan ausentes.");
    shutdown_bootstrap_locked();
    return false;
  }

  uint32_t device_count = 0;
  VkResult result =
      g_vk.enumerate_physical_devices(g_vk.instance, &device_count, nullptr);
  if (result != VK_SUCCESS || device_count == 0) {
    log_error("Nenhuma GPU Vulkan foi encontrada.", result);
    shutdown_bootstrap_locked();
    return false;
  }

  std::vector<VkPhysicalDevice> devices(device_count);
  result = g_vk.enumerate_physical_devices(
      g_vk.instance, &device_count, devices.data());
  if (result != VK_SUCCESS || device_count == 0) {
    log_error("Falha ao enumerar as GPUs Vulkan.", result);
    shutdown_bootstrap_locked();
    return false;
  }

  int best_score = -1;
  VkPhysicalDevice best_device = VK_NULL_HANDLE;
  VkPhysicalDeviceProperties best_properties{};

  for (uint32_t i = 0; i < device_count; ++i) {
    VkPhysicalDeviceProperties properties{};
    g_vk.get_physical_device_properties(devices[i], &properties);
    int score = 0;
    switch (properties.deviceType) {
      case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: score = 400; break;
      case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: score = 300; break;
      case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: score = 200; break;
      case VK_PHYSICAL_DEVICE_TYPE_CPU: score = 100; break;
      default: score = 0; break;
    }
    __android_log_print(ANDROID_LOG_INFO, kTag,
        "GPU detectada: %s | tipo=%u | Vulkan %u.%u.%u",
        properties.deviceName, static_cast<unsigned>(properties.deviceType),
        VK_VERSION_MAJOR(properties.apiVersion),
        VK_VERSION_MINOR(properties.apiVersion),
        VK_VERSION_PATCH(properties.apiVersion));
    if (score > best_score) {
      best_score = score;
      best_device = devices[i];
      best_properties = properties;
    }
  }

  if (best_device == VK_NULL_HANDLE) {
    log_error("Nao foi possivel selecionar uma GPU Vulkan.");
    shutdown_bootstrap_locked();
    return false;
  }

  g_vk.physical_device = best_device;
  g_vk.device_name = best_properties.deviceName;
  g_vk.api_version = best_properties.apiVersion;
  g_vk.ready = true;

  __android_log_print(ANDROID_LOG_INFO, kTag,
      "Bootstrap independente concluido: GPU=%s, API=%u.%u.%u. "
      "Device, filas e swapchain ainda nao foram criados.",
      g_vk.device_name.c_str(),
      VK_VERSION_MAJOR(g_vk.api_version),
      VK_VERSION_MINOR(g_vk.api_version),
      VK_VERSION_PATCH(g_vk.api_version));
  return true;
}
} // namespace

namespace vkfe_new {

void set_backend(int mode) {
  std::lock_guard<std::mutex> lock(g_mutex);
  const bool requested = mode == 2;
  g_requested.store(requested, std::memory_order_release);
  if (!requested) {
    shutdown_bootstrap_locked();
    return;
  }
  initialize_bootstrap_locked();
}

bool vulkan_requested() {
  // The bootstrap only discovers the GPU. Do not advertise a render backend
  // until our own device, surface, swapchain and presentation path are ready.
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
  std::lock_guard<std::mutex> lock(g_mutex);
  g_requested.store(false, std::memory_order_release);
  shutdown_bootstrap_locked();
}

} // namespace vkfe_new
