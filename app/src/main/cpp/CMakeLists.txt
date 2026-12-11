cmake_minimum_required(VERSION 3.22.1)
project(m64plus_native LANGUAGES CXX)

add_library(vulkan_probe SHARED vulkan_probe.cpp)
find_library(log-lib log)
find_library(android-lib android)
target_link_libraries(vulkan_probe PRIVATE ${log-lib} dl)

add_library(m64plus_libretro SHARED
    libretro_host.cpp
    libretro_vulkan.cpp
)
target_include_directories(m64plus_libretro PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
# O APK de depuração também usa código nativo otimizado no frontend Vulkan.
target_compile_options(m64plus_libretro PRIVATE -O3)
target_compile_definitions(m64plus_libretro PRIVATE VK_USE_PLATFORM_ANDROID_KHR=1)
target_link_libraries(m64plus_libretro PRIVATE ${log-lib} ${android-lib} dl)
