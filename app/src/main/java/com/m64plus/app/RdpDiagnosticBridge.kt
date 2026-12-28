package com.m64plus.app

/** Isolated phone-side diagnostic for the original RDP fill-cycle prototype. */
internal object RdpDiagnosticBridge {
    init {
        System.loadLibrary("m64plus_rdp_diagnostic")
    }

    external fun nativeRenderFillCycleTest(width: Int, height: Int): IntArray
}
