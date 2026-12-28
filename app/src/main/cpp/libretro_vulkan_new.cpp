#include "libretro_vulkan_new.h"
#include "libretro_vulkan_legacy.h"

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
  PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR get_surface_capabilities = nullptr;
  PFN_vkGetPhysicalDeviceSurfaceFormatsKHR get_surface_formats = nullptr;
  PFN_vkGetPhysicalDeviceSurfacePresentModesKHR get_surface_present_modes = nullptr;
  PFN_vkEnumerateDeviceExtensionProperties enumerate_device_extensions = nullptr;
  PFN_vkDestroyDevice destroy_device = nullptr;
  PFN_vkEnumeratePhysicalDevices enumerate_physical_devices = nullptr;
  PFN_vkGetPhysicalDeviceProperties get_physical_device_properties = nullptr;
  PFN_vkGetPhysicalDeviceQueueFamilyProperties get_queue_family_properties = nullptr;
  PFN_vkCreateDevice create_device = nullptr;
  PFN_vkDeviceWaitIdle device_wait_idle = nullptr;
  VkSurfaceCapabilitiesKHR surface_capabilities{};
  VkSurfaceFormatKHR surface_format{};
  VkPresentModeKHR present_mode = VK_PRESENT_MODE_FIFO_KHR;
  VkExtent2D swapchain_extent{};
  uint32_t swapchain_image_count = 0;
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  ANativeWindow* window = nullptr;
  PFN_vkGetDeviceQueue get_device_queue = nullptr;
  PFN_vkCreateSwapchainKHR create_swapchain = nullptr;
  PFN_vkDestroySwapchainKHR destroy_swapchain = nullptr;
  PFN_vkGetSwapchainImagesKHR get_swapchain_images = nullptr;
  PFN_vkCreateImageView create_image_view = nullptr;
  PFN_vkDestroyImageView destroy_image_view = nullptr;
  PFN_vkCreateSemaphore create_semaphore = nullptr;
  PFN_vkDestroySemaphore destroy_semaphore = nullptr;
  PFN_vkCreateCommandPool create_command_pool = nullptr;
  PFN_vkDestroyCommandPool destroy_command_pool = nullptr;
  PFN_vkAllocateCommandBuffers allocate_command_buffers = nullptr;
  PFN_vkResetCommandBuffer reset_command_buffer = nullptr;
  PFN_vkBeginCommandBuffer begin_command_buffer = nullptr;
  PFN_vkEndCommandBuffer end_command_buffer = nullptr;
  PFN_vkCmdPipelineBarrier cmd_pipeline_barrier = nullptr;
  PFN_vkCmdClearColorImage cmd_clear_color_image = nullptr;
  PFN_vkCreateFence create_fence = nullptr;
  PFN_vkDestroyFence destroy_fence = nullptr;
  PFN_vkWaitForFences wait_for_fences = nullptr;
  PFN_vkResetFences reset_fences = nullptr;
  PFN_vkAcquireNextImageKHR acquire_next_image = nullptr;
  PFN_vkQueueSubmit queue_submit = nullptr;
  PFN_vkQueuePresentKHR queue_present = nullptr;
  VkCommandPool command_pool = VK_NULL_HANDLE;
  VkCommandBuffer frame_command_buffer = VK_NULL_HANDLE;
  VkFence frame_fence = VK_NULL_HANDLE;
  bool frame_submitted = false;
  VkSwapchainKHR swapchain = VK_NULL_HANDLE;
  std::vector<VkImage> swapchain_images;
  std::vector<VkImageView> swapchain_image_views;
  VkSemaphore image_available = VK_NULL_HANDLE;
  std::vector<VkSemaphore> render_finished;
  bool swapchain_ready = false;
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
  if (g_vk.device != VK_NULL_HANDLE && g_vk.device_wait_idle)
    g_vk.device_wait_idle(g_vk.device);
  if (g_vk.device != VK_NULL_HANDLE && g_vk.destroy_image_view) {
    for (VkImageView view : g_vk.swapchain_image_views)
      if (view != VK_NULL_HANDLE)
        g_vk.destroy_image_view(g_vk.device, view, nullptr);
  }
  g_vk.swapchain_image_views.clear();
  if (g_vk.device != VK_NULL_HANDLE && g_vk.destroy_semaphore) {
    if (g_vk.image_available != VK_NULL_HANDLE)
      g_vk.destroy_semaphore(g_vk.device, g_vk.image_available, nullptr);
    for (VkSemaphore semaphore : g_vk.render_finished)
      if (semaphore != VK_NULL_HANDLE)
        g_vk.destroy_semaphore(g_vk.device, semaphore, nullptr);
  }
  g_vk.image_available = VK_NULL_HANDLE;
  g_vk.render_finished.clear();
  if (g_vk.device != VK_NULL_HANDLE && g_vk.destroy_fence && g_vk.frame_fence != VK_NULL_HANDLE)
    g_vk.destroy_fence(g_vk.device, g_vk.frame_fence, nullptr);
  g_vk.frame_fence = VK_NULL_HANDLE;
  g_vk.frame_submitted = false;
  if (g_vk.device != VK_NULL_HANDLE && g_vk.destroy_command_pool && g_vk.command_pool != VK_NULL_HANDLE)
    g_vk.destroy_command_pool(g_vk.device, g_vk.command_pool, nullptr);
  g_vk.command_pool = VK_NULL_HANDLE;
  g_vk.frame_command_buffer = VK_NULL_HANDLE;
  if (g_vk.swapchain != VK_NULL_HANDLE && g_vk.destroy_swapchain &&
      g_vk.device != VK_NULL_HANDLE) {
    g_vk.destroy_swapchain(g_vk.device, g_vk.swapchain, nullptr);
  }
  g_vk.swapchain = VK_NULL_HANDLE;
  g_vk.swapchain_images.clear();
  g_vk.swapchain_ready = false;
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
  g_vk.device_wait_idle = nullptr;
  g_vk.create_swapchain = nullptr;
  g_vk.destroy_swapchain = nullptr;
  g_vk.get_swapchain_images = nullptr;
  g_vk.create_image_view = nullptr;
  g_vk.destroy_image_view = nullptr;
  g_vk.create_semaphore = nullptr;
  g_vk.destroy_semaphore = nullptr;
  g_vk.create_command_pool = nullptr;
  g_vk.destroy_command_pool = nullptr;
  g_vk.allocate_command_buffers = nullptr;
  g_vk.reset_command_buffer = nullptr;
  g_vk.begin_command_buffer = nullptr;
  g_vk.end_command_buffer = nullptr;
  g_vk.cmd_pipeline_barrier = nullptr;
  g_vk.cmd_clear_color_image = nullptr;
  g_vk.create_fence = nullptr;
  g_vk.destroy_fence = nullptr;
  g_vk.wait_for_fences = nullptr;
  g_vk.reset_fences = nullptr;
  g_vk.acquire_next_image = nullptr;
  g_vk.queue_submit = nullptr;
  g_vk.queue_present = nullptr;
  g_vk.surface_capabilities = {};
  g_vk.surface_format = {};
  g_vk.present_mode = VK_PRESENT_MODE_FIFO_KHR;
  g_vk.swapchain_extent = {};
  g_vk.swapchain_image_count = 0;

  if (g_vk.surface != VK_NULL_HANDLE && g_vk.destroy_surface &&
      g_vk.instance != VK_NULL_HANDLE) {
    g_vk.destroy_surface(g_vk.instance, g_vk.surface, nullptr);
  }
  g_vk.surface = VK_NULL_HANDLE;
  g_vk.surface_ready = false;
  if (g_vk.window) {
    ANativeWindow_release(g_vk.window);
    g_vk.window = nullptr;
  }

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
  g_vk.enumerate_instance_extensions = nullptr;
  g_vk.create_android_surface = nullptr;
  g_vk.destroy_surface = nullptr;
  g_vk.get_surface_support = nullptr;
  g_vk.get_surface_capabilities = nullptr;
  g_vk.get_surface_formats = nullptr;
  g_vk.get_surface_present_modes = nullptr;
  g_vk.enumerate_device_extensions = nullptr;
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

  g_vk.enumerate_instance_extensions =
      load_instance_function<PFN_vkEnumerateInstanceExtensionProperties>(
          g_vk.get_proc, VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties");
  const auto create_instance = load_instance_function<PFN_vkCreateInstance>(
      g_vk.get_proc, VK_NULL_HANDLE, "vkCreateInstance");
  if (!create_instance || !g_vk.enumerate_instance_extensions) {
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

  uint32_t instance_extension_count = 0;
  VkResult extension_result = g_vk.enumerate_instance_extensions(
      nullptr, &instance_extension_count, nullptr);
  if (extension_result != VK_SUCCESS || instance_extension_count == 0) {
    log_error("Nao foi possivel enumerar extensoes Vulkan da instancia.", extension_result);
    shutdown_bootstrap_locked();
    return false;
  }
  std::vector<VkExtensionProperties> instance_extensions(instance_extension_count);
  extension_result = g_vk.enumerate_instance_extensions(
      nullptr, &instance_extension_count, instance_extensions.data());
  bool has_surface = false;
  bool has_android_surface = false;
  if (extension_result == VK_SUCCESS) {
    for (const auto& ext : instance_extensions) {
      if (std::strcmp(ext.extensionName, VK_KHR_SURFACE_EXTENSION_NAME) == 0)
        has_surface = true;
      if (std::strcmp(ext.extensionName, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME) == 0)
        has_android_surface = true;
    }
  }
  if (!has_surface || !has_android_surface) {
    log_error("Extensoes VK_KHR_surface/VK_KHR_android_surface indisponiveis.",
              extension_result);
    shutdown_bootstrap_locked();
    return false;
  }

  const char* enabled_instance_extensions[] = {
      VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME};
  VkInstanceCreateInfo create_info{};
  create_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  create_info.pApplicationInfo = &app;
  create_info.enabledExtensionCount = 2;
  create_info.ppEnabledExtensionNames = enabled_instance_extensions;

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
  g_vk.create_android_surface =
      load_instance_function<PFN_vkCreateAndroidSurfaceKHR>(
          g_vk.get_proc, g_vk.instance, "vkCreateAndroidSurfaceKHR");
  g_vk.destroy_surface =
      load_instance_function<PFN_vkDestroySurfaceKHR>(
          g_vk.get_proc, g_vk.instance, "vkDestroySurfaceKHR");
  g_vk.get_surface_support =
      load_instance_function<PFN_vkGetPhysicalDeviceSurfaceSupportKHR>(
          g_vk.get_proc, g_vk.instance, "vkGetPhysicalDeviceSurfaceSupportKHR");
  g_vk.get_surface_capabilities =
      load_instance_function<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>(
          g_vk.get_proc, g_vk.instance, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
  g_vk.get_surface_formats =
      load_instance_function<PFN_vkGetPhysicalDeviceSurfaceFormatsKHR>(
          g_vk.get_proc, g_vk.instance, "vkGetPhysicalDeviceSurfaceFormatsKHR");
  g_vk.get_surface_present_modes =
      load_instance_function<PFN_vkGetPhysicalDeviceSurfacePresentModesKHR>(
          g_vk.get_proc, g_vk.instance, "vkGetPhysicalDeviceSurfacePresentModesKHR");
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

  if (!g_vk.destroy_instance || !g_vk.create_android_surface ||
      !g_vk.destroy_surface || !g_vk.get_surface_support ||
      !g_vk.get_surface_capabilities || !g_vk.get_surface_formats ||
      !g_vk.get_surface_present_modes ||
      !g_vk.enumerate_physical_devices || !g_vk.get_physical_device_properties ||
      !g_vk.get_queue_family_properties || !g_vk.enumerate_device_extensions ||
      !g_vk.create_device || !g_vk.get_device_proc) {
    log_error("Funcoes Vulkan para superficie, GPU e device ausentes.");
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

bool initialize_device_locked(ANativeWindow* window) {
  if (!window) {
    log_error("Janela Android nula ao inicializar Vulkan.");
    return false;
  }
  if (g_vk.device_ready && g_vk.window == window) return true;
  // A previous partial initialization must be torn down before retrying;
  // otherwise a second VkDevice could overwrite and leak the first one.
  if (g_vk.device != VK_NULL_HANDLE ||
      (g_vk.window != nullptr && g_vk.window != window))
    shutdown_bootstrap_locked();
  if (!initialize_instance_locked()) return false;

  if (g_vk.window != window) {
    if (g_vk.surface != VK_NULL_HANDLE && g_vk.destroy_surface)
      g_vk.destroy_surface(g_vk.instance, g_vk.surface, nullptr);
    g_vk.surface = VK_NULL_HANDLE;
    g_vk.surface_ready = false;
    if (g_vk.window) ANativeWindow_release(g_vk.window);
    g_vk.window = window;
    ANativeWindow_acquire(g_vk.window);
  }
  if (g_vk.surface == VK_NULL_HANDLE) {
    VkAndroidSurfaceCreateInfoKHR surface_info{};
    surface_info.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
    surface_info.window = g_vk.window;
    const VkResult surface_result = g_vk.create_android_surface(
        g_vk.instance, &surface_info, nullptr, &g_vk.surface);
    if (surface_result != VK_SUCCESS || g_vk.surface == VK_NULL_HANDLE) {
      log_error("Falha ao criar VkSurfaceKHR para a janela Android.", surface_result);
      g_vk.surface = VK_NULL_HANDLE;
      return false;
    }
    g_vk.surface_ready = true;
  }

  uint32_t physical_count = 0;
  VkResult enumerate_result = g_vk.enumerate_physical_devices(
      g_vk.instance, &physical_count, nullptr);
  if (enumerate_result != VK_SUCCESS || physical_count == 0) {
    log_error("Nenhuma GPU Vulkan disponivel para a superficie Android.", enumerate_result);
    return false;
  }
  std::vector<VkPhysicalDevice> physical_devices(physical_count);
  enumerate_result = g_vk.enumerate_physical_devices(
      g_vk.instance, &physical_count, physical_devices.data());
  if (enumerate_result != VK_SUCCESS || physical_count == 0) {
    log_error("Falha ao enumerar GPUs para apresentacao Android.", enumerate_result);
    return false;
  }

  VkPhysicalDevice selected_device = VK_NULL_HANDLE;
  uint32_t selected_family = UINT32_MAX;
  int selected_score = -1;
  VkPhysicalDeviceProperties selected_properties{};
  for (uint32_t device_index = 0; device_index < physical_count; ++device_index) {
    VkPhysicalDevice candidate = physical_devices[device_index];
    VkPhysicalDeviceProperties properties{};
    g_vk.get_physical_device_properties(candidate, &properties);

    uint32_t family_count = 0;
    g_vk.get_queue_family_properties(candidate, &family_count, nullptr);
    if (family_count == 0) continue;
    std::vector<VkQueueFamilyProperties> families(family_count);
    g_vk.get_queue_family_properties(candidate, &family_count, families.data());

    uint32_t candidate_family = UINT32_MAX;
    int queue_score = -1;
    for (uint32_t family = 0; family < family_count; ++family) {
      if (families[family].queueCount == 0 ||
          (families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0)
        continue;
      VkBool32 can_present = VK_FALSE;
      const VkResult present_result = g_vk.get_surface_support(
          candidate, family, g_vk.surface, &can_present);
      if (present_result != VK_SUCCESS || can_present != VK_TRUE) continue;
      int score = 1;
      if ((families[family].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0) score += 2;
      if ((families[family].queueFlags & VK_QUEUE_TRANSFER_BIT) != 0) score += 1;
      if (score > queue_score) {
        queue_score = score;
        candidate_family = family;
      }
    }
    if (candidate_family == UINT32_MAX) continue;

    uint32_t extension_count = 0;
    VkResult ext_result = g_vk.enumerate_device_extensions(
        candidate, nullptr, &extension_count, nullptr);
    if (ext_result != VK_SUCCESS || extension_count == 0) continue;
    std::vector<VkExtensionProperties> extensions(extension_count);
    ext_result = g_vk.enumerate_device_extensions(
        candidate, nullptr, &extension_count, extensions.data());
    if (ext_result != VK_SUCCESS) continue;
    bool candidate_has_swapchain = false;
    for (const auto& ext : extensions) {
      if (std::strcmp(ext.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0) {
        candidate_has_swapchain = true;
        break;
      }
    }
    if (!candidate_has_swapchain) continue;

    int device_score = 0;
    switch (properties.deviceType) {
      case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: device_score = 400; break;
      case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: device_score = 300; break;
      case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: device_score = 200; break;
      case VK_PHYSICAL_DEVICE_TYPE_CPU: device_score = 100; break;
      default: device_score = 0; break;
    }
    const int total_score = device_score + queue_score;
    __android_log_print(ANDROID_LOG_INFO, kTag,
        "GPU compativel com Android surface: %s | fila=%u | score=%d",
        properties.deviceName, candidate_family, total_score);
    if (total_score > selected_score) {
      selected_score = total_score;
      selected_device = candidate;
      selected_family = candidate_family;
      selected_properties = properties;
    }
  }

  if (selected_device == VK_NULL_HANDLE || selected_family == UINT32_MAX) {
    log_error("Nenhuma GPU possui fila grafica, apresentacao Android e VK_KHR_swapchain.");
    return false;
  }
  g_vk.physical_device = selected_device;
  g_vk.device_name = selected_properties.deviceName;
  g_vk.api_version = selected_properties.apiVersion;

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
  g_vk.device_wait_idle = reinterpret_cast<PFN_vkDeviceWaitIdle>(
      g_vk.get_device_proc(g_vk.device, "vkDeviceWaitIdle"));
  g_vk.create_swapchain = reinterpret_cast<PFN_vkCreateSwapchainKHR>(
      g_vk.get_device_proc(g_vk.device, "vkCreateSwapchainKHR"));
  g_vk.destroy_swapchain = reinterpret_cast<PFN_vkDestroySwapchainKHR>(
      g_vk.get_device_proc(g_vk.device, "vkDestroySwapchainKHR"));
  g_vk.get_swapchain_images = reinterpret_cast<PFN_vkGetSwapchainImagesKHR>(
      g_vk.get_device_proc(g_vk.device, "vkGetSwapchainImagesKHR"));
  g_vk.create_image_view = reinterpret_cast<PFN_vkCreateImageView>(
      g_vk.get_device_proc(g_vk.device, "vkCreateImageView"));
  g_vk.destroy_image_view = reinterpret_cast<PFN_vkDestroyImageView>(
      g_vk.get_device_proc(g_vk.device, "vkDestroyImageView"));
  g_vk.create_semaphore = reinterpret_cast<PFN_vkCreateSemaphore>(
      g_vk.get_device_proc(g_vk.device, "vkCreateSemaphore"));
  g_vk.destroy_semaphore = reinterpret_cast<PFN_vkDestroySemaphore>(
      g_vk.get_device_proc(g_vk.device, "vkDestroySemaphore"));
  g_vk.create_command_pool = reinterpret_cast<PFN_vkCreateCommandPool>(g_vk.get_device_proc(g_vk.device, "vkCreateCommandPool"));
  g_vk.destroy_command_pool = reinterpret_cast<PFN_vkDestroyCommandPool>(g_vk.get_device_proc(g_vk.device, "vkDestroyCommandPool"));
  g_vk.allocate_command_buffers = reinterpret_cast<PFN_vkAllocateCommandBuffers>(g_vk.get_device_proc(g_vk.device, "vkAllocateCommandBuffers"));
  g_vk.reset_command_buffer = reinterpret_cast<PFN_vkResetCommandBuffer>(g_vk.get_device_proc(g_vk.device, "vkResetCommandBuffer"));
  g_vk.begin_command_buffer = reinterpret_cast<PFN_vkBeginCommandBuffer>(g_vk.get_device_proc(g_vk.device, "vkBeginCommandBuffer"));
  g_vk.end_command_buffer = reinterpret_cast<PFN_vkEndCommandBuffer>(g_vk.get_device_proc(g_vk.device, "vkEndCommandBuffer"));
  g_vk.cmd_pipeline_barrier = reinterpret_cast<PFN_vkCmdPipelineBarrier>(g_vk.get_device_proc(g_vk.device, "vkCmdPipelineBarrier"));
  g_vk.cmd_clear_color_image = reinterpret_cast<PFN_vkCmdClearColorImage>(g_vk.get_device_proc(g_vk.device, "vkCmdClearColorImage"));
  g_vk.create_fence = reinterpret_cast<PFN_vkCreateFence>(g_vk.get_device_proc(g_vk.device, "vkCreateFence"));
  g_vk.destroy_fence = reinterpret_cast<PFN_vkDestroyFence>(g_vk.get_device_proc(g_vk.device, "vkDestroyFence"));
  g_vk.wait_for_fences = reinterpret_cast<PFN_vkWaitForFences>(g_vk.get_device_proc(g_vk.device, "vkWaitForFences"));
  g_vk.reset_fences = reinterpret_cast<PFN_vkResetFences>(g_vk.get_device_proc(g_vk.device, "vkResetFences"));
  g_vk.acquire_next_image = reinterpret_cast<PFN_vkAcquireNextImageKHR>(g_vk.get_device_proc(g_vk.device, "vkAcquireNextImageKHR"));
  g_vk.queue_submit = reinterpret_cast<PFN_vkQueueSubmit>(g_vk.get_device_proc(g_vk.device, "vkQueueSubmit"));
  g_vk.queue_present = reinterpret_cast<PFN_vkQueuePresentKHR>(g_vk.get_device_proc(g_vk.device, "vkQueuePresentKHR"));
  if (!g_vk.destroy_device || !g_vk.get_device_queue || !g_vk.device_wait_idle ||
      !g_vk.create_swapchain || !g_vk.destroy_swapchain ||
      !g_vk.get_swapchain_images || !g_vk.create_image_view ||
      !g_vk.destroy_image_view || !g_vk.create_semaphore ||
      !g_vk.destroy_semaphore || !g_vk.create_command_pool || !g_vk.destroy_command_pool ||
      !g_vk.allocate_command_buffers || !g_vk.reset_command_buffer ||
      !g_vk.begin_command_buffer || !g_vk.end_command_buffer || !g_vk.cmd_pipeline_barrier || !g_vk.cmd_clear_color_image ||
      !g_vk.create_fence || !g_vk.destroy_fence || !g_vk.wait_for_fences ||
      !g_vk.reset_fences || !g_vk.acquire_next_image || !g_vk.queue_submit || !g_vk.queue_present) {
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

  VkResult surface_result = g_vk.get_surface_capabilities(
      g_vk.physical_device, g_vk.surface, &g_vk.surface_capabilities);
  if (surface_result != VK_SUCCESS) {
    log_error("Falha ao consultar capacidades da superficie.", surface_result);
    return false;
  }

  uint32_t format_count = 0;
  surface_result = g_vk.get_surface_formats(
      g_vk.physical_device, g_vk.surface, &format_count, nullptr);
  if (surface_result != VK_SUCCESS || format_count == 0) {
    log_error("Superficie Android sem formatos Vulkan compativeis.", surface_result);
    return false;
  }
  std::vector<VkSurfaceFormatKHR> formats(format_count);
  surface_result = g_vk.get_surface_formats(
      g_vk.physical_device, g_vk.surface, &format_count, formats.data());
  if (surface_result != VK_SUCCESS || format_count == 0) {
    log_error("Falha ao obter formatos da superficie.", surface_result);
    return false;
  }
  g_vk.surface_format = formats[0];
  for (const auto& format : formats) {
    if (format.format == VK_FORMAT_B8G8R8A8_UNORM &&
        format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
      g_vk.surface_format = format;
      break;
    }
    if (format.format == VK_FORMAT_R8G8B8A8_UNORM &&
        format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
      g_vk.surface_format = format;
  }

  uint32_t mode_count = 0;
  surface_result = g_vk.get_surface_present_modes(
      g_vk.physical_device, g_vk.surface, &mode_count, nullptr);
  if (surface_result != VK_SUCCESS || mode_count == 0) {
    log_error("Superficie Android sem modos de apresentacao.", surface_result);
    return false;
  }
  std::vector<VkPresentModeKHR> modes(mode_count);
  surface_result = g_vk.get_surface_present_modes(
      g_vk.physical_device, g_vk.surface, &mode_count, modes.data());
  if (surface_result != VK_SUCCESS || mode_count == 0) {
    log_error("Falha ao obter modos de apresentacao.", surface_result);
    return false;
  }
  g_vk.present_mode = VK_PRESENT_MODE_FIFO_KHR;
  for (const auto mode : modes) {
    if (mode == VK_PRESENT_MODE_MAILBOX_KHR) {
      g_vk.present_mode = mode;
      break;
    }
  }

  const VkExtent2D current = g_vk.surface_capabilities.currentExtent;
  if (current.width != UINT32_MAX) {
    g_vk.swapchain_extent = current;
  } else {
    const uint32_t width = static_cast<uint32_t>(ANativeWindow_getWidth(g_vk.window));
    const uint32_t height = static_cast<uint32_t>(ANativeWindow_getHeight(g_vk.window));
    g_vk.swapchain_extent.width = width < g_vk.surface_capabilities.minImageExtent.width
        ? g_vk.surface_capabilities.minImageExtent.width
        : (width > g_vk.surface_capabilities.maxImageExtent.width
            ? g_vk.surface_capabilities.maxImageExtent.width : width);
    g_vk.swapchain_extent.height = height < g_vk.surface_capabilities.minImageExtent.height
        ? g_vk.surface_capabilities.minImageExtent.height
        : (height > g_vk.surface_capabilities.maxImageExtent.height
            ? g_vk.surface_capabilities.maxImageExtent.height : height);
  }
  if (g_vk.swapchain_extent.width == 0 || g_vk.swapchain_extent.height == 0) {
    log_error("Dimensoes da superficie Android invalidas para swapchain.");
    return false;
  }

  g_vk.swapchain_image_count = g_vk.surface_capabilities.minImageCount + 1;
  if (g_vk.surface_capabilities.maxImageCount > 0 &&
      g_vk.swapchain_image_count > g_vk.surface_capabilities.maxImageCount)
    g_vk.swapchain_image_count = g_vk.surface_capabilities.maxImageCount;

  const VkImageUsageFlags required_usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if ((g_vk.surface_capabilities.supportedUsageFlags & required_usage) != required_usage) {
    log_error("A superficie Android nao suporta transfer destination para a imagem de teste.");
    return false;
  }

  VkCompositeAlphaFlagBitsKHR composite_alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
  const VkCompositeAlphaFlagBitsKHR alpha_modes[] = {
      VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
      VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
      VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
      VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR};
  bool alpha_supported = false;
  for (const auto alpha : alpha_modes) {
    if ((g_vk.surface_capabilities.supportedCompositeAlpha & alpha) != 0) {
      composite_alpha = alpha;
      alpha_supported = true;
      break;
    }
  }
  if (!alpha_supported) {
    log_error("A superficie nao oferece modo composite alpha compativel.");
    return false;
  }

  VkSwapchainCreateInfoKHR swapchain_info{};
  swapchain_info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
  swapchain_info.surface = g_vk.surface;
  swapchain_info.minImageCount = g_vk.swapchain_image_count;
  swapchain_info.imageFormat = g_vk.surface_format.format;
  swapchain_info.imageColorSpace = g_vk.surface_format.colorSpace;
  swapchain_info.imageExtent = g_vk.swapchain_extent;
  swapchain_info.imageArrayLayers = 1;
  swapchain_info.imageUsage = required_usage;
  swapchain_info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
  swapchain_info.queueFamilyIndexCount = 0;
  swapchain_info.pQueueFamilyIndices = nullptr;
  swapchain_info.preTransform = g_vk.surface_capabilities.currentTransform;
  swapchain_info.compositeAlpha = composite_alpha;
  swapchain_info.presentMode = g_vk.present_mode;
  swapchain_info.clipped = VK_TRUE;
  swapchain_info.oldSwapchain = VK_NULL_HANDLE;

  const VkResult swapchain_result = g_vk.create_swapchain(
      g_vk.device, &swapchain_info, nullptr, &g_vk.swapchain);
  if (swapchain_result != VK_SUCCESS || g_vk.swapchain == VK_NULL_HANDLE) {
    log_error("Falha ao criar a swapchain Vulkan Android.", swapchain_result);
    g_vk.swapchain = VK_NULL_HANDLE;
    return false;
  }

  uint32_t actual_image_count = 0;
  VkResult images_result = g_vk.get_swapchain_images(
      g_vk.device, g_vk.swapchain, &actual_image_count, nullptr);
  if (images_result != VK_SUCCESS || actual_image_count == 0) {
    log_error("Falha ao consultar imagens da swapchain.", images_result);
    return false;
  }
  g_vk.swapchain_images.resize(actual_image_count);
  images_result = g_vk.get_swapchain_images(
      g_vk.device, g_vk.swapchain, &actual_image_count,
      g_vk.swapchain_images.data());
  if (images_result != VK_SUCCESS || actual_image_count == 0) {
    log_error("Falha ao obter imagens da swapchain.", images_result);
    g_vk.swapchain_images.clear();
    return false;
  }
  g_vk.swapchain_images.resize(actual_image_count);
  g_vk.swapchain_image_views.resize(actual_image_count, VK_NULL_HANDLE);
  for (uint32_t i = 0; i < actual_image_count; ++i) {
    VkImageViewCreateInfo view_info{};
    view_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_info.image = g_vk.swapchain_images[i];
    view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_info.format = g_vk.surface_format.format;
    view_info.components.r = VK_COMPONENT_SWIZZLE_IDENTITY;
    view_info.components.g = VK_COMPONENT_SWIZZLE_IDENTITY;
    view_info.components.b = VK_COMPONENT_SWIZZLE_IDENTITY;
    view_info.components.a = VK_COMPONENT_SWIZZLE_IDENTITY;
    view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view_info.subresourceRange.baseMipLevel = 0;
    view_info.subresourceRange.levelCount = 1;
    view_info.subresourceRange.baseArrayLayer = 0;
    view_info.subresourceRange.layerCount = 1;
    const VkResult view_result = g_vk.create_image_view(
        g_vk.device, &view_info, nullptr, &g_vk.swapchain_image_views[i]);
    if (view_result != VK_SUCCESS) {
      log_error("Falha ao criar image view da swapchain.", view_result);
      return false;
    }
  }

  VkSemaphoreCreateInfo semaphore_info{};
  semaphore_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
  VkResult semaphore_result = g_vk.create_semaphore(
      g_vk.device, &semaphore_info, nullptr, &g_vk.image_available);
  if (semaphore_result != VK_SUCCESS) {
    log_error("Falha ao criar semaforo de aquisicao.", semaphore_result);
    return false;
  }
  VkCommandPoolCreateInfo pool_info{};
  pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
  pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  pool_info.queueFamilyIndex = selected_family;
  VkResult command_result = g_vk.create_command_pool(g_vk.device, &pool_info, nullptr, &g_vk.command_pool);
  if (command_result != VK_SUCCESS) { log_error("Falha ao criar command pool Vulkan.", command_result); return false; }
  VkCommandBufferAllocateInfo command_info{};
  command_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
  command_info.commandPool = g_vk.command_pool;
  command_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  command_info.commandBufferCount = 1;
  command_result = g_vk.allocate_command_buffers(g_vk.device, &command_info, &g_vk.frame_command_buffer);
  if (command_result != VK_SUCCESS) { log_error("Falha ao alocar command buffer Vulkan.", command_result); return false; }
  VkFenceCreateInfo fence_info{};
  fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
  fence_info.flags = VK_FENCE_CREATE_SIGNALED_BIT;
  command_result = g_vk.create_fence(g_vk.device, &fence_info, nullptr, &g_vk.frame_fence);
  if (command_result != VK_SUCCESS) { log_error("Falha ao criar fence de sincronizacao.", command_result); return false; }
  g_vk.render_finished.resize(actual_image_count, VK_NULL_HANDLE);
  for (uint32_t i = 0; i < actual_image_count; ++i) {
    semaphore_result = g_vk.create_semaphore(g_vk.device, &semaphore_info, nullptr, &g_vk.render_finished[i]);
    if (semaphore_result != VK_SUCCESS) { log_error("Falha ao criar semaforo individual da imagem.", semaphore_result); return false; }
  }
  g_vk.swapchain_image_count = actual_image_count;
  g_vk.swapchain_ready = true;
  g_vk.graphics_queue_family = selected_family;
  g_vk.device_ready = true;
  __android_log_print(ANDROID_LOG_INFO, kTag,
      "Swapchain criada: GPU=%s fila=%u formato=%d colorSpace=%d "
      "extent=%ux%u presentMode=%d imagens=%u.",
      g_vk.device_name.c_str(), selected_family,
      static_cast<int>(g_vk.surface_format.format),
      static_cast<int>(g_vk.surface_format.colorSpace),
      g_vk.swapchain_extent.width, g_vk.swapchain_extent.height,
      static_cast<int>(g_vk.present_mode), g_vk.swapchain_image_count);
  return true;
}
} // namespace

namespace vkfe_new {

void set_backend(int mode) {
  const bool requested = mode == 2;
  g_requested.store(requested, std::memory_order_release);
  if (requested) {
    // The Vulkan frontend owns negotiation, swapchain synchronization and
    // image handoff. Reuse the proven transport while the independent RDP
    // rasterizer is brought online; do not create a competing VkDevice here.
    vkfe_legacy::set_backend(2);
  } else {
    vkfe_legacy::shutdown_public();
    std::lock_guard<std::mutex> lock(g_mutex);
    shutdown_bootstrap_locked();
  }
}

bool vulkan_requested() {
  // Negotiation must be accepted before a VkDevice/swapchain can exist.
  return g_requested.load(std::memory_order_acquire) &&
         vkfe_legacy::vulkan_requested();
}

bool is_active() {
  return g_requested.load(std::memory_order_acquire) &&
         vkfe_legacy::is_active();
}

bool initialize_surface(ANativeWindow* window) {
  // Surface/device creation is performed as part of the core negotiation.
  // This preflight only validates that the Android window is available.
  return g_requested.load(std::memory_order_acquire) && window != nullptr;
}

bool on_negotiation_iface(const void* iface, ANativeWindow* window) {
  if (!g_requested.load(std::memory_order_acquire) || !iface || !window)
    return false;
  return vkfe_legacy::on_negotiation_iface(iface, window);
}

bool get_render_interface(void** out) {
  return g_requested.load(std::memory_order_acquire) &&
         vkfe_legacy::get_render_interface(out);
}

void context_reset() { vkfe_legacy::context_reset(); }
void context_destroy() { vkfe_legacy::context_destroy(); }
bool begin_frame() {
  return g_requested.load(std::memory_order_acquire) &&
         vkfe_legacy::begin_frame();
}
void consume_signal_semaphore() { vkfe_legacy::consume_signal_semaphore(); }
void present(unsigned width, unsigned height) {
  if (g_requested.load(std::memory_order_acquire)) {
    vkfe_legacy::present(width, height);
    return;
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_vk.device_ready || !g_vk.swapchain_ready || !g_vk.frame_command_buffer ||
      !g_vk.frame_fence || !g_vk.graphics_queue) return;
  if (g_vk.frame_submitted) {
    VkResult r = g_vk.wait_for_fences(g_vk.device, 1, &g_vk.frame_fence, VK_TRUE, UINT64_MAX);
    if (r != VK_SUCCESS) { log_error("Falha ao aguardar fence do quadro anterior.", r); return; }
    g_vk.frame_submitted = false;
  }
  uint32_t image_index = 0;
  VkResult r = g_vk.acquire_next_image(g_vk.device, g_vk.swapchain, UINT64_MAX,
      g_vk.image_available, VK_NULL_HANDLE, &image_index);
  if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) { log_error("Falha ao adquirir imagem da swapchain.", r); return; }
  if (image_index >= g_vk.swapchain_images.size() || image_index >= g_vk.render_finished.size()) {
    log_error("Indice de imagem adquirido fora dos limites."); return;
  }
  r = g_vk.reset_command_buffer(g_vk.frame_command_buffer, 0);
  if (r != VK_SUCCESS) { log_error("Falha ao reiniciar command buffer.", r); return; }
  VkCommandBufferBeginInfo begin{};
  begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  r = g_vk.begin_command_buffer(g_vk.frame_command_buffer, &begin);
  if (r != VK_SUCCESS) { log_error("Falha ao iniciar command buffer.", r); return; }
  VkImageMemoryBarrier to_transfer{};
  to_transfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  to_transfer.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  to_transfer.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  to_transfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  to_transfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  to_transfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  to_transfer.image = g_vk.swapchain_images[image_index];
  to_transfer.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  to_transfer.subresourceRange.levelCount = 1;
  to_transfer.subresourceRange.layerCount = 1;
  g_vk.cmd_pipeline_barrier(g_vk.frame_command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &to_transfer);
  VkClearColorValue clear_color{};
  clear_color.float32[0] = 0.035f;
  clear_color.float32[1] = 0.075f;
  clear_color.float32[2] = 0.13f;
  clear_color.float32[3] = 1.0f;
  VkImageSubresourceRange clear_range{};
  clear_range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  clear_range.levelCount = 1;
  clear_range.layerCount = 1;
  g_vk.cmd_clear_color_image(g_vk.frame_command_buffer, g_vk.swapchain_images[image_index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear_color, 1, &clear_range);
  VkImageMemoryBarrier to_present{};
  to_present.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  to_present.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  to_present.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  to_present.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
  to_present.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  to_present.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  to_present.image = g_vk.swapchain_images[image_index];
  to_present.subresourceRange = clear_range;
  g_vk.cmd_pipeline_barrier(g_vk.frame_command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &to_present);
  r = g_vk.end_command_buffer(g_vk.frame_command_buffer);
  if (r != VK_SUCCESS) { log_error("Falha ao finalizar command buffer.", r); return; }
  r = g_vk.reset_fences(g_vk.device, 1, &g_vk.frame_fence);
  if (r != VK_SUCCESS) { log_error("Falha ao reiniciar fence.", r); return; }
  const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
  VkSubmitInfo submit{};
  submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  submit.waitSemaphoreCount = 1;
  submit.pWaitSemaphores = &g_vk.image_available;
  submit.pWaitDstStageMask = &wait_stage;
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &g_vk.frame_command_buffer;
  submit.signalSemaphoreCount = 1;
  submit.pSignalSemaphores = &g_vk.render_finished[image_index];
  r = g_vk.queue_submit(g_vk.graphics_queue, 1, &submit, g_vk.frame_fence);
  if (r != VK_SUCCESS) { log_error("Falha ao enviar comandos a fila grafica.", r); shutdown_bootstrap_locked(); return; }
  g_vk.frame_submitted = true;
  VkPresentInfoKHR info{};
  info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
  info.waitSemaphoreCount = 1;
  info.pWaitSemaphores = &g_vk.render_finished[image_index];
  info.swapchainCount = 1;
  info.pSwapchains = &g_vk.swapchain;
  info.pImageIndices = &image_index;
  r = g_vk.queue_present(g_vk.graphics_queue, &info);
  if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
    log_error("Falha ao apresentar imagem Vulkan.", r);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) g_vk.swapchain_ready = false;
  }
}

void shutdown_public() {
  g_requested.store(false, std::memory_order_release);
  vkfe_legacy::shutdown_public();
  std::lock_guard<std::mutex> lock(g_mutex);
  shutdown_bootstrap_locked();
}

} // namespace vkfe_new
