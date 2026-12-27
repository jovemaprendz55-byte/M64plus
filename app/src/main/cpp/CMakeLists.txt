cmake_minimum_required(VERSION 3.22.1)
project(m64plus_native LANGUAGES CXX)

add_library(vulkan_probe SHARED vulkan_probe.cpp)
find_library(log-lib log)
find_library(android-lib android)
target_link_libraries(vulkan_probe PRIVATE ${log-lib} dl)

add_library(m64plus_libretro SHARED
    libretro_host.cpp
    libretro_vulkan.cpp
    libretro_vulkan_router.cpp
    libretro_vulkan_new.cpp
    n64_renderer/rdp_command_stream.cpp
    n64_renderer/rdp_dma_reader.cpp
    n64_renderer/rdp_dma_pipeline.cpp
    n64_renderer/rdp_state.cpp
    n64_renderer/rdp_triangle.cpp
    n64_renderer/rdp_depth.cpp
    n64_renderer/rdp_framebuffer.cpp
)
target_include_directories(m64plus_libretro PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
# O APK de depuração também usa código nativo otimizado no frontend Vulkan.
target_compile_options(m64plus_libretro PRIVATE -O3 -flto=thin)
target_link_options(m64plus_libretro PRIVATE -flto=thin)
target_compile_definitions(m64plus_libretro PRIVATE VK_USE_PLATFORM_ANDROID_KHR=1)
target_link_libraries(m64plus_libretro PRIVATE ${log-lib} ${android-lib} dl)

# Teste isolado do RDP autoral. Não seleciona nem substitui o renderer dos jogos.
add_library(m64plus_rdp_diagnostic SHARED
    rdp_diagnostic_jni.cpp
    n64_renderer/rdp_command_stream.cpp
    n64_renderer/rdp_state.cpp
    n64_renderer/rdp_triangle.cpp
    n64_renderer/rdp_depth.cpp
    n64_renderer/rdp_framebuffer.cpp
)
target_include_directories(m64plus_rdp_diagnostic PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(m64plus_rdp_diagnostic PRIVATE -O2)
target_link_libraries(m64plus_rdp_diagnostic PRIVATE ${log-lib})

# Diagnóstico independente do backend Glide64mk2; não altera o host Vulkan.
add_library(m64plus_glide_probe SHARED glide64_probe.cpp)
target_compile_options(m64plus_glide_probe PRIVATE -O2)
target_link_libraries(m64plus_glide_probe PRIVATE ${log-lib} dl)
