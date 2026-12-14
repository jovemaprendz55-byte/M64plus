package paulscode.android.mupen64plusae.jni;

/**
 * JNI compatibility bridge expected by the Mupen64Plus Android input plugin.
 * Signatures must match app/src/main/jni/mupen64plus-input-android/plugin.c.
 */
public final class NativeInput {
    static {
        System.loadLibrary("mupen64plus-input-android");
    }

    private NativeInput() {}

    public static native void init();

    // The native plugin expects signed integer axes in the range [-80, 80].
    public static native void setState(
            int controllerNum,
            boolean[] buttons,
            double axisX,
            double axisY,
            boolean isDigital
    );

    public static native void setConfig(int controllerNum, boolean plugged, int pakType);

    // Called from native code when the controller requests rumble.
    public static void rumble(int controllerNum, boolean active) {
        // Vibration feedback can be connected later; input must remain functional without it.
    }
}
