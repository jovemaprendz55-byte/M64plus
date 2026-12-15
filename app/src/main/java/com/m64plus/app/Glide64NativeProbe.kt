package com.m64plus.app

import android.view.Surface

/**
 * Diagnóstico de carregamento do backend Glide64. Não inicia o emulador
 * nem altera o backend Vulkan.
 */
internal class Glide64NativeProbe {
    companion object {
        init {
            System.loadLibrary("m64plus_glide_probe")
        }
    }

    external fun check(): String

    /** Initializes the real Mupen64Plus core and attaches the packaged plugins, without opening a ROM. */
    external fun checkRuntime(configDirectory: String, dataDirectory: String): String

    /** Tests ROM-open, EGL surface and plugin attachment without running frames. */
    external fun checkRomAttach(surface: Surface, romPath: String, configDirectory: String, dataDirectory: String): String

    /** Starts a persistent Glide64 session; returns immediately after the execute worker starts. */
    external fun nativeGlide64Start(surface: Surface, romPath: String, configDirectory: String, dataDirectory: String): String
    external fun nativeGlide64Stop()
    /** Rebinds the active emulator to a newly-created Android Surface without reopening the ROM. */
    external fun nativeGlide64SetSurface(surface: Surface): Boolean
    external fun nativeGlide64SetPaused(paused: Boolean)
    external fun nativeGlide64SaveState(path: String): Boolean
    external fun nativeGlide64LoadState(path: String): Boolean
    /** 1/-1 = load success/failure, 2/-2 = save success/failure, 0 = pending. */
    external fun nativeGlide64GetStateResult(): Int
    external fun nativeGlide64GetFrames(): Int
}
