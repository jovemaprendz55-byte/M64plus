cmake_minimum_required(VERSION 3.22.1)
project(m64plus_native LANGUAGES CXX)

add_library(vulkan_probe SHARED vulkan_probe.cpp)
find_library(log-lib log)
find_library(android-lib android)
find_library(vulkan-lib vulkan)
target_link_libraries(vulkan_probe PRIVATE ${log-lib} ${vulkan-lib})

add_library(m64plus_libretro SHARED
    libretro_host.cpp
    libretro_vulkan.cpp
)
target_include_directories(m64plus_libretro PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(m64plus_libretro PRIVATE VK_USE_PLATFORM_ANDROID_KHR=1)
target_link_libraries(m64plus_libretro PRIVATE ${log-lib} ${android-lib} dl)
