package com.m64plus.app

import android.view.Surface

/**
 * Native libretro host. The game loop must run on a dedicated worker thread;
 * never call nativeRunFrame from the Compose/UI thread.
 */
internal class LibretroBridge {
    companion object {
        init {
            System.loadLibrary("m64plus_libretro")
        }
    }

    external fun nativeStart(
        surface: Surface,
        profileId: Int,
        corePath: String,
        romPath: String,
        systemDirectory: String,
        saveDirectory: String
    ): Boolean

    external fun nativeRunFrame()
    external fun nativeGetAudioSampleRate(): Int
    external fun nativeGetFrameRate(): Double
    external fun nativeGetLastError(): String
    external fun nativeSetButton(buttonId: Int, pressed: Boolean)
    external fun nativeSetAnalog(axis: Int, value: Int)
    external fun nativeDrainAudioBuffer(maxSamples: Int): ShortArray
    external fun nativeRequestSaveState(path: String): Boolean
    external fun nativeRequestLoadState(path: String): Boolean
    /** 1 = success, -1 = failure, 0 = no completed operation. */
    external fun nativeGetStateResult(): Int
    external fun nativeStop()
}
