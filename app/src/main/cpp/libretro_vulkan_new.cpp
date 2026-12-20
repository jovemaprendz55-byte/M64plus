#include "libretro_vulkan_new.h"

#include <android/log.h>
#include <atomic>
#include <dlfcn.h>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h>

namespace {
constexpr const char* kTag = "m64plus-vulkan-new";

struct VulkanBootstrap {
  void* loader = nullptr;
  PFN_vkGetInstanceProcAddr get_proc = nullptr;
  PFN_vkGetDeviceProcAddr get_device_proc = nullptr;
  PFN_vkDestroyInstance destroy_instance = nullptr;
  PFN_vkEnumerateInstanceExtensionProperties enumerate_instance_extensions = nullptr;
  PFN_vkCreateAndroidSurfaceKHR create_android_surface = nullptr;
  PFN_vkDestroySurfaceKHR destroy_surface = nullptr;
  PFN_vkGetPhysicalDeviceSurfaceSupportKHR get_surface_support = nullptr;
  PFN_vkEnumerateDeviceExtensionProperties enumerate_device_extensions = nullptr;
  PFN_vkDestroyDevice destroy_device = nullptr;
  PFN_vkEnumeratePhysicalDevices enumerate_physical_devices = nullptr;
  PFN_vkGetPhysicalDeviceProperties get_physical_device_properties = nullptr;
  PFN_vkGetPhysicalDeviceQueueFamilyProperties get_queue_family_properties = nullptr;
  PFN_vkCreateDevice create_device = nullptr;
  PFN_vkDeviceWaitIdle device_wait_idle = nullptr;
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  ANativeWindow* window = nullptr;
  PFN_vkGetDeviceQueue get_device_queue = nullptr;
  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice physical_device = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  VkQueue graphics_queue = VK_NULL_HANDLE;
  uint32_t graphics_queue_family = UINT32_MAX;
  bool surface_ready = false;
  std::string device_name;
  uint32_t api_version = VK_API_VERSION_1_0;
  bool instance_ready = false;
  bool device_ready = false;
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
  if (g_vk.device != VK_NULL_HANDLE && g_vk.destroy_device) {
    g_vk.destroy_device(g_vk.device, nullptr);
  }
  g_vk.device = VK_NULL_HANDLE;
  g_vk.graphics_queue = VK_NULL_HANDLE;
  g_vk.graphics_queue_family = UINT32_MAX;
  g_vk.device_ready = false;
  g_vk.destroy_device = nullptr;
  g_vk.get_device_queue = nullptr;
  g_vk.get_device_proc = nullptr;

  if (g_vk.instance != VK_NULL_HANDLE && g_vk.destroy_instance) {
    g_vk.destroy_instance(g_vk.instance, nullptr);
  }
  g_vk.instance = VK_NULL_HANDLE;
  g_vk.physical_device = VK_NULL_HANDLE;
  g_vk.device_name.clear();
  g_vk.instance_ready = false;
  g_vk.destroy_instance = nullptr;
  g_vk.enumerate_physical_devices = nullptr;
  g_vk.get_physical_device_properties = nullptr;
  g_vk.get_queue_family_properties = nullptr;
  g_vk.create_device = nullptr;
  if (g_vk.loader) dlclose(g_vk.loader);
  g_vk.loader = nullptr;
  g_vk.get_proc = nullptr;
}

bool initialize_instance_locked() {
  if (g_vk.instance_ready) return true;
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
  g_vk.get_queue_family_properties =
      load_instance_function<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
          g_vk.get_proc, g_vk.instance, "vkGetPhysicalDeviceQueueFamilyProperties");
  g_vk.enumerate_device_extensions =
      load_instance_function<PFN_vkEnumerateDeviceExtensionProperties>(
          g_vk.get_proc, g_vk.instance, "vkEnumerateDeviceExtensionProperties");
  g_vk.create_device =
      load_instance_function<PFN_vkCreateDevice>(
          g_vk.get_proc, g_vk.instance, "vkCreateDevice");
  g_vk.get_device_proc =
      load_instance_function<PFN_vkGetDeviceProcAddr>(
          g_vk.get_proc, g_vk.instance, "vkGetDeviceProcAddr");

  if (!g_vk.destroy_instance || !g_vk.enumerate_physical_devices ||
      !g_vk.get_physical_device_properties || !g_vk.get_queue_family_properties ||
      !g_vk.enumerate_device_extensions || !g_vk.create_device || !g_vk.get_device_proc) {
    log_error("Funcoes Vulkan para descobrir GPU e criar device ausentes.");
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
  g_vk.instance_ready = true;
  return true;
}

bool initialize_device_locked() {
  if (g_vk.device_ready) return true;
  if (!initialize_instance_locked()) return false;

  uint32_t family_count = 0;
  g_vk.get_queue_family_properties(g_vk.physical_device, &family_count, nullptr);
  if (family_count == 0) {
    log_error("A GPU nao anunciou familias de filas Vulkan.");
    return false;
  }

  std::vector<VkQueueFamilyProperties> families(family_count);
  g_vk.get_queue_family_properties(g_vk.physical_device, &family_count,
                                   families.data());

  uint32_t selected_family = UINT32_MAX;
  int selected_score = -1;
  for (uint32_t i = 0; i < family_count; ++i) {
    const VkQueueFlags flags = families[i].queueFlags;
    if (families[i].queueCount == 0 || (flags & VK_QUEUE_GRAPHICS_BIT) == 0)
      continue;
    int score = 1;
    if ((flags & VK_QUEUE_COMPUTE_BIT) != 0) score += 2;
    if ((flags & VK_QUEUE_TRANSFER_BIT) != 0) score += 1;
    if (score > selected_score) {
      selected_score = score;
      selected_family = i;
    }
  }

  if (selected_family == UINT32_MAX) {
    log_error("A GPU nao possui fila com suporte a graficos.");
    return false;
  }

  uint32_t device_ext_count = 0;
  VkResult device_ext_result = g_vk.enumerate_device_extensions(
      g_vk.physical_device, nullptr, &device_ext_count, nullptr);
  if (device_ext_result != VK_SUCCESS || device_ext_count == 0) {
    log_error("Nao foi possivel enumerar extensoes da GPU.", device_ext_result);
    return false;
  }
  std::vector<VkExtensionProperties> device_extensions(device_ext_count);
  device_ext_result = g_vk.enumerate_device_extensions(
      g_vk.physical_device, nullptr, &device_ext_count, device_extensions.data());
  bool has_swapchain = false;
  if (device_ext_result == VK_SUCCESS) {
    for (const auto& ext : device_extensions)
      if (std::strcmp(ext.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0) has_swapchain = true;
  }
  if (!has_swapchain) {
    log_error("GPU nao oferece VK_KHR_swapchain.");
    return false;
  }

  const float priority = 1.0f;
  VkDeviceQueueCreateInfo queue_info{};
  queue_info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
  queue_info.queueFamilyIndex = selected_family;
  queue_info.queueCount = 1;
  queue_info.pQueuePriorities = &priority;

  VkPhysicalDeviceFeatures features{};
  VkDeviceCreateInfo device_info{};
  device_info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  device_info.queueCreateInfoCount = 1;
  device_info.pQueueCreateInfos = &queue_info;
  device_info.pEnabledFeatures = &features;
  const char* device_extension_names[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
  device_info.enabledExtensionCount = 1;
  device_info.ppEnabledExtensionNames = device_extension_names;

  const VkResult result = g_vk.create_device(
      g_vk.physical_device, &device_info, nullptr, &g_vk.device);
  if (result != VK_SUCCESS || g_vk.device == VK_NULL_HANDLE) {
    log_error("Falha ao criar o VkDevice independente.", result);
    g_vk.device = VK_NULL_HANDLE;
    return false;
  }

  g_vk.destroy_device = reinterpret_cast<PFN_vkDestroyDevice>(
      g_vk.get_device_proc(g_vk.device, "vkDestroyDevice"));
  g_vk.get_device_queue = reinterpret_cast<PFN_vkGetDeviceQueue>(
      g_vk.get_device_proc(g_vk.device, "vkGetDeviceQueue"));
  if (!g_vk.destroy_device || !g_vk.get_device_queue) {
    log_error("Funcoes do VkDevice nao puderam ser carregadas.");
    if (g_vk.destroy_device) g_vk.destroy_device(g_vk.device, nullptr);
    g_vk.device = VK_NULL_HANDLE;
    g_vk.destroy_device = nullptr;
    return false;
  }

  g_vk.get_device_queue(g_vk.device, selected_family, 0, &g_vk.graphics_queue);
  if (g_vk.graphics_queue == VK_NULL_HANDLE) {
    log_error("A fila grafica Vulkan nao foi criada corretamente.");
    g_vk.destroy_device(g_vk.device, nullptr);
    g_vk.device = VK_NULL_HANDLE;
    g_vk.destroy_device = nullptr;
    g_vk.get_device_queue = nullptr;
    return false;
  }

  g_vk.graphics_queue_family = selected_family;
  g_vk.device_ready = true;
  __android_log_print(ANDROID_LOG_INFO, kTag,
      "VkDevice independente criado: GPU=%s, familia_grafica=%u, "
      "fila_grafica=ativa. Surface, swapchain e renderizacao ainda pendentes.",
      g_vk.device_name.c_str(), selected_family);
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
  // Device creation is deferred until the Android native window is supplied
  // through the libretro Vulkan negotiation callback.
  initialize_instance_locked();
}

bool vulkan_requested() {
  // Device/queue creation is not enough to expose a presentable renderer.
  return false;
}

bool is_active() { return false; }

bool on_negotiation_iface(const void*, ANativeWindow* window) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_requested.load(std::memory_order_acquire)) return false;
  (void)window;
  return initialize_device_locked();
}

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
