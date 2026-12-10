#include <jni.h>
#include <vulkan/vulkan.h>
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace {
constexpr jint HAS_VULKAN_11 = 0x01;
constexpr jint HAS_8BIT_STORAGE = 0x02;
constexpr jint HAS_16BIT_STORAGE = 0x04;
constexpr jint HAS_EXTERNAL_MEMORY_HOST = 0x08;

bool has_extension(const std::vector<VkExtensionProperties>& extensions, const char* name) {
    return std::any_of(extensions.begin(), extensions.end(), [name](const VkExtensionProperties& item) {
        return std::string(item.extensionName) == name;
    });
}
}

extern "C" JNIEXPORT jint JNICALL
Java_com_m64plus_app_VulkanProbe_nativeGetCapabilities(JNIEnv*, jobject) {
    uint32_t loader_version = VK_API_VERSION_1_0;
    auto enumerate_version = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
        vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceVersion"));
    if (enumerate_version && enumerate_version(&loader_version) != VK_SUCCESS) return 0;
    if (loader_version < VK_API_VERSION_1_1) return 0;

    VkApplicationInfo app_info{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app_info.pApplicationName = "M64plus Vulkan Probe";
    app_info.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo create_info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    create_info.pApplicationInfo = &app_info;

    VkInstance instance = VK_NULL_HANDLE;
    if (vkCreateInstance(&create_info, nullptr, &instance) != VK_SUCCESS) return 0;

    uint32_t device_count = 0;
    if (vkEnumeratePhysicalDevices(instance, &device_count, nullptr) != VK_SUCCESS || device_count == 0) {
        vkDestroyInstance(instance, nullptr);
        return 0;
    }
    std::vector<VkPhysicalDevice> devices(device_count);
    if (vkEnumeratePhysicalDevices(instance, &device_count, devices.data()) != VK_SUCCESS) {
        vkDestroyInstance(instance, nullptr);
        return 0;
    }

    jint best = 0;
    for (VkPhysicalDevice device : devices) {
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(device, &properties);
        jint flags = properties.apiVersion >= VK_API_VERSION_1_1 ? HAS_VULKAN_11 : 0;

        uint32_t extension_count = 0;
        vkEnumerateDeviceExtensionProperties(device, nullptr, &extension_count, nullptr);
        std::vector<VkExtensionProperties> extensions(extension_count);
        if (extension_count > 0) {
            vkEnumerateDeviceExtensionProperties(device, nullptr, &extension_count, extensions.data());
        }
        if (has_extension(extensions, "VK_KHR_8bit_storage")) flags |= HAS_8BIT_STORAGE;
        if (has_extension(extensions, "VK_KHR_16bit_storage")) flags |= HAS_16BIT_STORAGE;
        if (has_extension(extensions, "VK_EXT_external_memory_host")) flags |= HAS_EXTERNAL_MEMORY_HOST;

        VkPhysicalDevice8BitStorageFeatures storage8{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_8BIT_STORAGE_FEATURES};
        VkPhysicalDevice16BitStorageFeatures storage16{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES};
        storage8.pNext = &storage16;
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &storage8;
        auto get_features2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
            vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2"));
        if (get_features2 && (flags & HAS_VULKAN_11)) {
            get_features2(device, &features);
            if (!storage8.storageBuffer8BitAccess) flags &= ~HAS_8BIT_STORAGE;
            if (!storage16.storageBuffer16BitAccess) flags &= ~HAS_16BIT_STORAGE;
        } else {
            flags &= ~(HAS_8BIT_STORAGE | HAS_16BIT_STORAGE);
        }

        if (__builtin_popcount(static_cast<unsigned int>(flags)) >
            __builtin_popcount(static_cast<unsigned int>(best))) best = flags;
    }

    vkDestroyInstance(instance, nullptr);
    return best;
}
