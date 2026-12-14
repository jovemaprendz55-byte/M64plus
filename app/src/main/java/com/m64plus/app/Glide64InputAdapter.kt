package com.m64plus.app

import paulscode.android.mupen64plusae.jni.NativeInput
import kotlin.math.pow

/**
 * Adapts the M64plus touchscreen controls to the Mupen64Plus Android input plugin.
 *
 * Button order is the exact BUTTON_BITS order in the pinned input plugin:
 * R, L, D, U, Start, Z, B, A, C-right, C-left, C-down, C-up, R-trigger, L-trigger.
 */
internal class Glide64InputAdapter {
    private val buttons = BooleanArray(16)
    private var axisX = 0f
    private var axisY = 0f
    private var initialized = false

    @Synchronized
    fun initialize() {
        if (initialized) return
        // This runs before nativeGlide64Start/ROM_OPEN. The input plugin copies
        // this plugged state into ControllerInfo during InitiateControllers().
        NativeInput.init()
        NativeInput.setConfig(0, true, 1) // controller 1, pak none
        sendState()
        initialized = true
    }

    @Synchronized
    fun setButton(pluginButtonIndex: Int, pressed: Boolean) {
        if (pluginButtonIndex !in 0..15) return
        buttons[pluginButtonIndex] = pressed
        if (initialized) sendState()
    }

    @Synchronized
    fun setAnalog(normalizedX: Float, normalizedY: Float) {
        // NativeInput.setState uses doubles, but the Android plugin expects
        // signed N64 axis values in the range [-80, 80].
        // Curva radial progressiva: dá mais precisão em movimentos parciais,
        // mas preserva 100% da amplitude quando o jogador empurra até a borda.
        val x = normalizedX.coerceIn(-1f, 1f)
        val y = normalizedY.coerceIn(-1f, 1f)
        val magnitude = kotlin.math.sqrt(x * x + y * y).coerceAtMost(1f)
        val deadzone = 0.08f
        val curvedMagnitude = if (magnitude <= deadzone) 0f else
            ((magnitude - deadzone) / (1f - deadzone)).pow(1.55f)
        val scale = if (magnitude > 0f) curvedMagnitude / magnitude else 0f
        axisX = x * scale * 80f
        // Android touch Y grows downward; the N64 stick expects positive Y upward.
        axisY = -y * scale * 80f
        if (initialized) sendState()
    }

    @Synchronized
    fun releaseAll() {
        buttons.fill(false)
        axisX = 0f
        axisY = 0f
        if (initialized) sendState()
    }

    @Synchronized
    private fun sendState() {
        NativeInput.setState(0, buttons.copyOf(), axisX.toDouble(), axisY.toDouble(), false)
    }
}
