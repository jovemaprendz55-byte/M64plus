cmake_minimum_required(VERSION 3.22.1)
project(vulkan_probe LANGUAGES CXX)

add_library(vulkan_probe SHARED
    vulkan_probe.cpp
    libretro_vulkan.cpp
)

find_library(log-lib log)
find_library(android-lib android)

# The Vulkan frontend loads libvulkan.so dynamically so devices without
# Vulkan support can still install and launch the application.
target_link_libraries(vulkan_probe PRIVATE ${log-lib} ${android-lib} dl)
