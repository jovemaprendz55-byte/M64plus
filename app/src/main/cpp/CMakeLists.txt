cmake_minimum_required(VERSION 3.22.1)
project(vulkan_probe LANGUAGES CXX)

add_library(vulkan_probe SHARED vulkan_probe.cpp)
find_library(log-lib log)
find_library(vulkan-lib vulkan)
target_link_libraries(vulkan_probe PRIVATE ${log-lib} ${vulkan-lib})
