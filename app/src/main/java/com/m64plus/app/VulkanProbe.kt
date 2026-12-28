package com.m64plus.app

internal class VulkanProbe {
    companion object {
        init {
            System.loadLibrary("vulkan_probe")
        }
    }

    external fun nativeGetCapabilities(): Int
}
