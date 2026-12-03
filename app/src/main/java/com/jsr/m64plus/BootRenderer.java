package com.jsr.m64plus;

import android.opengl.GLES20;
import android.opengl.GLSurfaceView;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;

import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.opengles.GL10;

/** GLES renderer: displays only framebuffer pixels produced by the emulated machine. */
final class BootRenderer implements GLSurfaceView.Renderer {
    private static final String TEXTURE_VERTEX =
            "attribute vec2 aPosition; attribute vec2 aTexCoord; varying vec2 vTexCoord;" +
            "void main(){gl_Position=vec4(aPosition,0.0,1.0);vTexCoord=aTexCoord;}";
    private static final String TEXTURE_FRAGMENT =
            "precision mediump float; varying vec2 vTexCoord; uniform sampler2D uTexture;" +
            "void main(){gl_FragColor=texture2D(uTexture,vTexCoord);}";
    private static final float[] QUAD = {
            -1f,-1f, 0f,1f,  1f,-1f, 1f,1f,
            -1f, 1f, 0f,0f,  1f, 1f, 1f,0f
    };

    private final long machineHandle;
    private final Object machineLock;
    private final FloatBuffer quadBuffer;
    private int textureProgram;
    private int textureId;
    private int quadPositionHandle;
    private int quadTexCoordHandle;
    private int samplerHandle;
    private int textureWidth;
    private int textureHeight;
    private ByteBuffer rgbaBuffer;

    BootRenderer(long handle, Object lock) {
        machineHandle = handle;
        machineLock = lock;
        quadBuffer = floatBuffer(QUAD);
    }

    private static FloatBuffer floatBuffer(float[] values) {
        ByteBuffer bytes = ByteBuffer.allocateDirect(values.length * 4).order(ByteOrder.nativeOrder());
        FloatBuffer buffer = bytes.asFloatBuffer();
        buffer.put(values);
        buffer.position(0);
        return buffer;
    }

    @Override public void onSurfaceCreated(GL10 gl, EGLConfig config) {
        GLES20.glClearColor(0.035f, 0.045f, 0.075f, 1f);
        GLES20.glDisable(GLES20.GL_DEPTH_TEST);
        textureProgram = linkProgram(TEXTURE_VERTEX, TEXTURE_FRAGMENT);
        quadPositionHandle = GLES20.glGetAttribLocation(textureProgram, "aPosition");
        quadTexCoordHandle = GLES20.glGetAttribLocation(textureProgram, "aTexCoord");
        samplerHandle = GLES20.glGetUniformLocation(textureProgram, "uTexture");
        int[] textures = new int[1];
        GLES20.glGenTextures(1, textures, 0);
        textureId = textures[0];
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, textureId);
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MIN_FILTER, GLES20.GL_NEAREST);
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MAG_FILTER, GLES20.GL_NEAREST);
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_WRAP_S, GLES20.GL_CLAMP_TO_EDGE);
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_WRAP_T, GLES20.GL_CLAMP_TO_EDGE);
    }

    private static int linkProgram(String vertexSource, String fragmentSource) {
        int vertex = compileShader(GLES20.GL_VERTEX_SHADER, vertexSource);
        int fragment = compileShader(GLES20.GL_FRAGMENT_SHADER, fragmentSource);
        int program = GLES20.glCreateProgram();
        GLES20.glAttachShader(program, vertex);
        GLES20.glAttachShader(program, fragment);
        GLES20.glLinkProgram(program);
        int[] status = new int[1];
        GLES20.glGetProgramiv(program, GLES20.GL_LINK_STATUS, status, 0);
        GLES20.glDeleteShader(vertex);
        GLES20.glDeleteShader(fragment);
        if (status[0] == 0) {
            String error = GLES20.glGetProgramInfoLog(program);
            GLES20.glDeleteProgram(program);
            throw new IllegalStateException("OpenGL program link failed: " + error);
        }
        return program;
    }

    private static int compileShader(int type, String source) {
        int shader = GLES20.glCreateShader(type);
        GLES20.glShaderSource(shader, source);
        GLES20.glCompileShader(shader);
        int[] status = new int[1];
        GLES20.glGetShaderiv(shader, GLES20.GL_COMPILE_STATUS, status, 0);
        if (status[0] == 0) {
            String error = GLES20.glGetShaderInfoLog(shader);
            GLES20.glDeleteShader(shader);
            throw new IllegalStateException("OpenGL shader compile failed: " + error);
        }
        return shader;
    }

    @Override public void onSurfaceChanged(GL10 gl, int width, int height) {
        // Preserve the Nintendo 64 4:3 display aspect ratio instead of stretching
        // the VI framebuffer to the phone's full-screen aspect ratio.
        GLES20.glClearColor(0f, 0f, 0f, 1f);
        int viewportWidth = width;
        int viewportHeight = height;
        if (width * 3 > height * 4) {
            viewportWidth = height * 4 / 3;
        } else {
            viewportHeight = width * 3 / 4;
        }
        int x = (width - viewportWidth) / 2;
        int y = (height - viewportHeight) / 2;
        GLES20.glViewport(x, y, viewportWidth, viewportHeight);
    }

    @Override public void onDrawFrame(GL10 gl) {
        GLES20.glClear(GLES20.GL_COLOR_BUFFER_BIT);
        int[] snapshot = null;
        synchronized (machineLock) {
            if (machineHandle != 0L) {
                snapshot = MainActivity.nativeGetFramebufferSnapshot(machineHandle);
            }
        }
        if (snapshot == null || snapshot.length < 3) return;
        int width = snapshot[0];
        int height = snapshot[1];
        long expected = 2L + (long) width * height;
        if (width <= 0 || height <= 0 || width > 1024 || height > 1024 ||
                expected != snapshot.length) return;
        uploadSnapshot(snapshot, width, height);
        drawTexture();
    }

    private void uploadSnapshot(int[] snapshot, int width, int height) {
        if (textureWidth == width && textureHeight == height) {
            // The texture storage is reused; only pixel contents change.
        } else {
            textureWidth = width;
            textureHeight = height;
            GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, textureId);
            GLES20.glTexImage2D(GLES20.GL_TEXTURE_2D, 0, GLES20.GL_RGBA,
                    width, height, 0, GLES20.GL_RGBA, GLES20.GL_UNSIGNED_BYTE, null);
        }
        int requiredBytes = width * height * 4;
        if (rgbaBuffer == null || rgbaBuffer.capacity() < requiredBytes) {
            rgbaBuffer = ByteBuffer.allocateDirect(requiredBytes).order(ByteOrder.nativeOrder());
        }
        rgbaBuffer.clear();
        for (int i = 2; i < snapshot.length; i++) {
            int argb = snapshot[i];
            rgbaBuffer.put((byte) ((argb >> 16) & 0xFF));
            rgbaBuffer.put((byte) ((argb >> 8) & 0xFF));
            rgbaBuffer.put((byte) (argb & 0xFF));
            rgbaBuffer.put((byte) ((argb >>> 24) & 0xFF));
        }
        rgbaBuffer.position(0);
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, textureId);
        GLES20.glTexSubImage2D(GLES20.GL_TEXTURE_2D, 0, 0, 0, width, height,
                GLES20.GL_RGBA, GLES20.GL_UNSIGNED_BYTE, rgbaBuffer);
    }

    private void drawTexture() {
        GLES20.glUseProgram(textureProgram);
        GLES20.glActiveTexture(GLES20.GL_TEXTURE0);
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, textureId);
        GLES20.glUniform1i(samplerHandle, 0);
        quadBuffer.position(0);
        GLES20.glEnableVertexAttribArray(quadPositionHandle);
        GLES20.glVertexAttribPointer(quadPositionHandle, 2, GLES20.GL_FLOAT, false, 4 * 4, quadBuffer);
        quadBuffer.position(2);
        GLES20.glEnableVertexAttribArray(quadTexCoordHandle);
        GLES20.glVertexAttribPointer(quadTexCoordHandle, 2, GLES20.GL_FLOAT, false, 4 * 4, quadBuffer);
        GLES20.glDrawArrays(GLES20.GL_TRIANGLE_STRIP, 0, 4);
        GLES20.glDisableVertexAttribArray(quadPositionHandle);
        GLES20.glDisableVertexAttribArray(quadTexCoordHandle);
    }

}
