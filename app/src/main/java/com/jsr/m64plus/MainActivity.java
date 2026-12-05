package com.jsr.m64plus;
import android.app.Activity;
import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioTrack;
import android.content.Intent;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.net.Uri;
import android.opengl.GLSurfaceView;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.TextView;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.graphics.drawable.GradientDrawable;
import android.widget.Toast;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
/** Android entry point with live VI video output and CPU/RSP/RDP runtime telemetry. */
public final class MainActivity extends Activity {
    private static final int REQUEST_OPEN_ROM = 6401;
    private static final int MAX_ROM_BYTES = 64 * 1024 * 1024;
    static { System.loadLibrary("m64plus_native"); }
    private GLSurfaceView glSurfaceView;
    private TextView cpuStatusView;
    private TextView cpuRuntimeView;
    private TextView rspRuntimeView;
    private TextView rdpRuntimeView;
    private final Handler uiHandler = new Handler(Looper.getMainLooper());
    private long rspInstructionsTotal;
    private long rdpCommandsTotal;
    private final Runnable statusRefresh = new Runnable() {
        @Override public void run() {
            refreshRuntimeStatus();
            if (!isFinishing()) uiHandler.postDelayed(this, 700L);
        }
    };
    private long nativeMachineHandle;
    private final Object nativeMachineLock = new Object();
    private volatile boolean cpuExecutionRequested;
    private volatile boolean cartridgeBooted;
    private Thread cpuExecutionThread;
    private static final int CPU_INSTRUCTIONS_PER_SLICE = 2048;
    private static final int AUDIO_SAMPLES_PER_WRITE = 1024;
    private volatile boolean audioPlaybackRequested;
    private Thread audioPlaybackThread;
    private AudioTrack audioTrack;
    private static native boolean nativeRdramSelfTest();
    private static native boolean nativeCpuSelfTest();
    private static native boolean nativeCpuBranchSelfTest();
    private static native boolean nativeCpuMemorySelfTest();
    private static native boolean nativeCp0SelfTest();
    private static native boolean nativeCpuExceptionIntegrationSelfTest();
    private static native boolean nativeCpuTlbInstructionSelfTest();
    private static native boolean nativeCpuTlbTranslationSelfTest();
    private static native boolean nativeCpuTlbProtectionSelfTest();
    private static native boolean nativeBusSelfTest();
    private static native boolean nativeCpuBusIntegrationSelfTest();
    private static native boolean nativeCpuMiInterruptSelfTest();
    private static native boolean nativeRspMachineSelfTest();
    private static native long nativeCreateMachine();
    private static native void nativeDestroyMachine(long handle);
    private static native boolean nativeResetMachine(long handle);
    private static native boolean nativeClearMachine(long handle);
    private static native long nativeMachineCpuPc(long handle);
    static native int[] nativeGetFramebufferSnapshot(long handle);
    private static native boolean nativeLoadCartridge(long handle, byte[] romData);
    private static native boolean nativeBootCartridgeHle(long handle);
    private static native boolean nativeBootCartridgeIpl3Hle(long handle);
    private static native int nativeRunCpuSlice(long handle, int instructionBudget);
    private static native int nativeReadAiSamples(long handle, short[] output);
    private static native int nativeGetAiSampleRate(long handle);
    private static native int nativeRunRspSlice(long handle, int instructionBudget);
    private static native int nativeRunRdpSlice(long handle, int commandBudget);
    private static native String nativeGetDiagnosticLog(long handle);
    private static native String nativeGetFramebufferDiagnostic(long handle);
    private static native String nativeMachineBusDiagnostics(long handle);
    @Override protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(null);
        nativeMachineHandle = nativeCreateMachine();
        requestWindowFeature(Window.FEATURE_NO_TITLE);
        getWindow().setFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN, WindowManager.LayoutParams.FLAG_FULLSCREEN);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);

        glSurfaceView = new GLSurfaceView(this);
        glSurfaceView.setEGLContextClientVersion(2);
        glSurfaceView.setPreserveEGLContextOnPause(true);
        glSurfaceView.setRenderer(new BootRenderer(nativeMachineHandle, nativeMachineLock));
        glSurfaceView.setRenderMode(GLSurfaceView.RENDERMODE_CONTINUOUSLY);

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(android.graphics.Color.BLACK);
        root.addView(glSurfaceView, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));

        int margin = dp(12);
        LinearLayout topBar = new LinearLayout(this);
        topBar.setOrientation(LinearLayout.HORIZONTAL);
        topBar.setGravity(android.view.Gravity.CENTER_VERTICAL);
        topBar.setPadding(dp(8), dp(5), dp(8), dp(5));
        topBar.setBackground(panelBackground(0xDD101820, dp(12)));
        Button openRomButton = makeButton("ABRIR ROM");
        openRomButton.setOnClickListener(view -> openRomPicker());
        Button copyLogsButton = makeButton("COPIAR LOGS");
        copyLogsButton.setOnClickListener(view -> copyDiagnosticLogs());
        topBar.addView(openRomButton, new LinearLayout.LayoutParams(0, dp(44), 1f));
        topBar.addView(copyLogsButton, new LinearLayout.LayoutParams(0, dp(44), 1f));
        FrameLayout.LayoutParams topParams = new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.WRAP_CONTENT,
                android.view.Gravity.TOP);
        topParams.setMargins(margin, margin, margin, 0);
        root.addView(topBar, topParams);

        LinearLayout runtimePanel = new LinearLayout(this);
        runtimePanel.setOrientation(LinearLayout.VERTICAL);
        runtimePanel.setPadding(dp(14), dp(10), dp(14), dp(10));
        runtimePanel.setBackground(panelBackground(0xE6101820, dp(14)));
        cpuStatusView = statusText("M64PLUS • AGUARDANDO ROM", 14, true);
        cpuRuntimeView = statusText("CPU MIPS: aguardando", 12, false);
        rspRuntimeView = statusText("RSP: aguardando", 12, false);
        rdpRuntimeView = statusText("RDP / VI: aguardando framebuffer", 12, false);
        runtimePanel.addView(cpuStatusView);
        runtimePanel.addView(cpuRuntimeView);
        runtimePanel.addView(rspRuntimeView);
        runtimePanel.addView(rdpRuntimeView);
        FrameLayout.LayoutParams bottomParams = new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.WRAP_CONTENT,
                android.view.Gravity.BOTTOM);
        bottomParams.setMargins(margin, 0, margin, margin);
        root.addView(runtimePanel, bottomParams);

        root.setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
        setContentView(root);
        uiHandler.post(statusRefresh);
    }

    private int dp(int value) {
        return (int) (value * getResources().getDisplayMetrics().density + 0.5f);
    }

    private GradientDrawable panelBackground(int color, int radius) {
        GradientDrawable shape = new GradientDrawable();
        shape.setColor(color);
        shape.setCornerRadius(radius);
        shape.setStroke(dp(1), 0x553B82A0);
        return shape;
    }

    private Button makeButton(String label) {
        Button button = new Button(this);
        button.setText(label);
        button.setTextSize(12);
        button.setTextColor(android.graphics.Color.WHITE);
        button.setAllCaps(false);
        button.setBackground(panelBackground(0xFF183447, dp(9)));
        return button;
    }

    private TextView statusText(String value, int size, boolean strong) {
        TextView text = new TextView(this);
        text.setText(value);
        text.setTextColor(android.graphics.Color.WHITE);
        text.setTextSize(size);
        text.setPadding(0, dp(2), 0, dp(2));
        if (strong) text.setTypeface(null, android.graphics.Typeface.BOLD);
        return text;
    }

    private String diagnosticLine(String diagnostic, String prefix, String fallback) {
        if (diagnostic == null) return fallback;
        for (String line : diagnostic.split("\\r?\\n")) {
            String trimmed = line.trim();
            if (trimmed.startsWith(prefix)) return trimmed;
        }
        return fallback;
    }

    private void refreshRuntimeStatus() {
        if (nativeMachineHandle == 0L) return;
        final String diagnostic;
        final String framebuffer;
        synchronized (nativeMachineLock) {
            if (nativeMachineHandle == 0L) return;
            diagnostic = nativeGetDiagnosticLog(nativeMachineHandle);
            framebuffer = nativeGetFramebufferDiagnostic(nativeMachineHandle);
        }
        if (cpuStatusView == null) return;
        cpuStatusView.setText(!cartridgeBooted
                ? "M64PLUS • AGUARDANDO ROM"
                : (cpuExecutionRequested ? "M64PLUS • PIPELINE EM EXECUÇÃO" : "M64PLUS • EXECUÇÃO PAUSADA"));
        cpuRuntimeView.setText(diagnosticLine(diagnostic, "CPU PC=", "CPU: sem dados"));
        rspRuntimeView.setText(diagnosticLine(diagnostic, "RSP halted=", "RSP: sem dados")
                + " • total da sessão=" + rspInstructionsTotal);
        String frameLine = diagnosticLine(diagnostic, "Framebuffer:", "Framebuffer: sem imagem selecionada");
        String frameState = framebuffer == null ? "" : framebuffer.replace('\n', ' ').trim();
        rdpRuntimeView.setText("RDP / VI • comandos=" + rdpCommandsTotal + "\n"
                + frameLine + (frameState.isEmpty() ? "" : "\n" + frameState));
    }

    private void copyDiagnosticLogs() {
        final String diagnostic;
        synchronized (nativeMachineLock) {
            diagnostic = nativeMachineHandle == 0L
                    ? "M64plus: máquina não inicializada."
                    : nativeGetDiagnosticLog(nativeMachineHandle);
        }
        String busDiagnostic;
        synchronized (nativeMachineLock) {
            busDiagnostic = nativeMachineHandle == 0L
                    ? "" : nativeMachineBusDiagnostics(nativeMachineHandle);
        }
        String report = "M64plus Android diagnostic\n" +
                "ROM iniciada: " + cartridgeBooted + "\n" +
                "Status: " + (cpuStatusView == null ? "indisponível" : cpuStatusView.getText()) + "\n" +
                (busDiagnostic.isEmpty() ? "" : busDiagnostic + "\n\n") +
                (diagnostic == null ? "Diagnóstico nativo indisponível." : diagnostic);
        ClipboardManager clipboard = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
        if (clipboard != null) {
            clipboard.setPrimaryClip(ClipData.newPlainText("M64plus logs", report));
            Toast.makeText(this, "Logs copiados. Cole aqui na conversa.", Toast.LENGTH_LONG).show();
        } else {
            Toast.makeText(this, "Não foi possível acessar a área de transferência.", Toast.LENGTH_LONG).show();
        }
    }

    private void openRomPicker() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        startActivityForResult(intent, REQUEST_OPEN_ROM);
    }

    @Override protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQUEST_OPEN_ROM && resultCode == RESULT_OK &&
                data != null && data.getData() != null) {
            loadRomInBackground(data.getData());
        }
    }

    private void loadRomInBackground(Uri uri) {
        stopCpuExecution();
        rspInstructionsTotal = 0L;
        rdpCommandsTotal = 0L;
        synchronized (nativeMachineLock) {
            if (nativeMachineHandle != 0L) nativeClearMachine(nativeMachineHandle);
        }
        cartridgeBooted = false;
        if (cpuStatusView != null) cpuStatusView.setText("Limpando estado anterior e carregando ROM...");
        new Thread(() -> {
            String message;
            try (InputStream input = getContentResolver().openInputStream(uri);
                 ByteArrayOutputStream output = new ByteArrayOutputStream()) {
                if (input == null) throw new IOException("Não foi possível abrir o arquivo");
                byte[] buffer = new byte[64 * 1024];
                int total = 0;
                int count;
                while ((count = input.read(buffer)) != -1) {
                    total += count;
                    if (total > MAX_ROM_BYTES) throw new IOException("ROM maior que 64 MiB");
                    output.write(buffer, 0, count);
                }
                byte[] romData = output.toByteArray();
                boolean loaded;
                boolean booted = false;
                synchronized (nativeMachineLock) {
                    loaded = nativeMachineHandle != 0L &&
                            nativeLoadCartridge(nativeMachineHandle, romData);
                    if (loaded) booted = nativeBootCartridgeIpl3Hle(nativeMachineHandle);
                }
                cartridgeBooted = loaded && booted;
                message = !loaded
                        ? "ROM inválida. Use uma ROM .z64 big-endian."
                        : (booted
                            ? "ROM carregada e IPL3 real iniciado por HLE. A execução completa do jogo ainda está em desenvolvimento."
                            : "ROM carregada, mas o boot HLE não aceitou o cabeçalho.");
            } catch (IOException exception) {
                message = "Erro ao abrir ROM: " + exception.getMessage();
                            }
            final String resultMessage = message;
            runOnUiThread(() -> {
                Toast.makeText(MainActivity.this, resultMessage, Toast.LENGTH_LONG).show();
                if (cpuStatusView != null) {
                    cpuStatusView.setText(cartridgeBooted
                            ? "ROM carregada. Verificando execução da CPU..."
                            : resultMessage);
                }
                if (cartridgeBooted) startCpuExecution();
            });
        }, "M64plus-ROM-loader").start();
    }

    private void startAudioPlayback() {
        if (audioPlaybackRequested || nativeMachineHandle == 0L) return;
        final int rate;
        synchronized (nativeMachineLock) {
            rate = Math.max(8000, Math.min(48000, nativeGetAiSampleRate(nativeMachineHandle)));
        }
        final int minimum = AudioTrack.getMinBufferSize(rate, AudioFormat.CHANNEL_OUT_STEREO,
                AudioFormat.ENCODING_PCM_16BIT);
        if (minimum <= 0) return;
        try {
            audioTrack = new AudioTrack(AudioManager.STREAM_MUSIC, rate,
                    AudioFormat.CHANNEL_OUT_STEREO, AudioFormat.ENCODING_PCM_16BIT,
                    Math.max(minimum, AUDIO_SAMPLES_PER_WRITE * 4), AudioTrack.MODE_STREAM);
            if (audioTrack.getState() != AudioTrack.STATE_INITIALIZED) {
                audioTrack.release();
                audioTrack = null;
                return;
            }
            audioPlaybackRequested = true;
            audioTrack.play();
            audioPlaybackThread = new Thread(() -> {
                final short[] buffer = new short[AUDIO_SAMPLES_PER_WRITE];
                int activeRate = rate;
                while (audioPlaybackRequested) {
                    int currentRate;
                    synchronized (nativeMachineLock) {
                        if (!audioPlaybackRequested || nativeMachineHandle == 0L) break;
                        nativeReadAiSamples(nativeMachineHandle, buffer);
                        currentRate = Math.max(8000, Math.min(48000,
                                nativeGetAiSampleRate(nativeMachineHandle)));
                    }
                    AudioTrack track = audioTrack;
                    if (currentRate != activeRate) {
                        try { track.setPlaybackRate(currentRate); activeRate = currentRate; }
                        catch (IllegalStateException | IllegalArgumentException ignored) { }
                    }
                    if (track == null) break;
                    if (track.write(buffer, 0, buffer.length) < 0) break;
                }
            }, "M64plus-Audio");
            audioPlaybackThread.start();
        } catch (IllegalArgumentException | IllegalStateException failure) {
            audioPlaybackRequested = false;
            if (audioTrack != null) {
                audioTrack.release();
                audioTrack = null;
            }
        }
    }

    private void stopAudioPlayback() {
        audioPlaybackRequested = false;
        Thread worker = audioPlaybackThread;
        if (worker != null && worker != Thread.currentThread()) {
            worker.interrupt();
            try { worker.join(500L); }
            catch (InterruptedException interrupted) { Thread.currentThread().interrupt(); }
        }
        audioPlaybackThread = null;
        if (audioTrack != null) {
            try { audioTrack.pause(); audioTrack.flush(); audioTrack.stop(); }
            catch (IllegalStateException ignored) { }
            audioTrack.release();
            audioTrack = null;
        }
    }

    private void startCpuExecution() {
        if (!cartridgeBooted || nativeMachineHandle == 0L || cpuExecutionRequested) return;
        cpuExecutionRequested = true;
        startAudioPlayback();
        if (cpuStatusView != null) cpuStatusView.setText("M64PLUS • CPU / RSP / RDP ATIVOS");
        cpuExecutionThread = new Thread(() -> {
            while (cpuExecutionRequested) {
                final int executed;
                synchronized (nativeMachineLock) {
                    if (!cpuExecutionRequested || nativeMachineHandle == 0L) break;
                    executed = nativeRunCpuSlice(nativeMachineHandle, CPU_INSTRUCTIONS_PER_SLICE);
                    if (executed > 0) {
                        rspInstructionsTotal += nativeRunRspSlice(nativeMachineHandle, 1024);
                        rdpCommandsTotal += nativeRunRdpSlice(nativeMachineHandle, 256);
                    }
                }
                if (executed <= 0) {
                    cpuExecutionRequested = false;
                    runOnUiThread(() -> {
                        if (cpuStatusView != null) cpuStatusView.setText("M64PLUS • CPU PAROU — VER LOGS");
                    });
                    break;
                }
                try {
                    Thread.sleep(1L);
                } catch (InterruptedException interrupted) {
                    Thread.currentThread().interrupt();
                    break;
                }
            }
        }, "M64plus-CPU");
        cpuExecutionThread.start();
    }

    private void stopCpuExecution() {
        cpuExecutionRequested = false;
        stopAudioPlayback();
        Thread worker = cpuExecutionThread;
        if (worker != null && worker != Thread.currentThread()) {
            worker.interrupt();
            try {
                worker.join(500L);
            } catch (InterruptedException interrupted) {
                Thread.currentThread().interrupt();
            }
        }
        cpuExecutionThread = null;
    }

    @Override protected void onDestroy() {
        uiHandler.removeCallbacks(statusRefresh);
        stopCpuExecution();
        if (glSurfaceView != null) glSurfaceView.onPause();
        synchronized (nativeMachineLock) {
            if (nativeMachineHandle != 0L) {
                nativeDestroyMachine(nativeMachineHandle);
                nativeMachineHandle = 0L;
            }
        }
        super.onDestroy();
    }
    @Override protected void onPause() { uiHandler.removeCallbacks(statusRefresh); stopCpuExecution(); if (glSurfaceView != null) glSurfaceView.onPause(); super.onPause(); }
    @Override protected void onResume() { super.onResume(); if (glSurfaceView != null) glSurfaceView.onResume(); uiHandler.post(statusRefresh); if (cartridgeBooted) startCpuExecution(); }
}
