package com.jsr.m64plus;
import android.app.Activity;
import android.content.Intent;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.net.Uri;
import android.opengl.GLSurfaceView;
import android.os.Bundle;
import android.os.SystemClock;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.TextView;
import android.widget.FrameLayout;
import android.widget.Toast;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
/** Android entry point; the triangle remains the visible graphics smoke test. */
public final class MainActivity extends Activity {
    private static final int REQUEST_OPEN_ROM = 6401;
    private static final int MAX_ROM_BYTES = 64 * 1024 * 1024;
    static { System.loadLibrary("m64plus_native"); }
    private GLSurfaceView glSurfaceView;
    private TextView cpuStatusView;
    private long nativeMachineHandle;
    private final Object nativeMachineLock = new Object();
    private volatile boolean cpuExecutionRequested;
    private volatile boolean cartridgeBooted;
    private Thread cpuExecutionThread;
    private static final int CPU_INSTRUCTIONS_PER_SLICE = 2048;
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
    private static native int nativeRunCpuSlice(long handle, int instructionBudget);
    private static native int nativeRunRspSlice(long handle, int instructionBudget);
    private static native int nativeRunRdpSlice(long handle, int commandBudget);
    private static native String nativeGetDiagnosticLog(long handle);
    private static native String nativeMachineBusDiagnostics(long handle);
    @Override protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(null);
        nativeMachineHandle = nativeCreateMachine();
        requestWindowFeature(Window.FEATURE_NO_TITLE);
        getWindow().setFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN, WindowManager.LayoutParams.FLAG_FULLSCREEN);
        glSurfaceView = new GLSurfaceView(this);
        glSurfaceView.setEGLContextClientVersion(2);
        glSurfaceView.setPreserveEGLContextOnPause(true);
        glSurfaceView.setRenderer(new BootRenderer(nativeMachineHandle, nativeMachineLock));
        glSurfaceView.setRenderMode(GLSurfaceView.RENDERMODE_CONTINUOUSLY);
        glSurfaceView.setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
        FrameLayout root = new FrameLayout(this);
        root.addView(glSurfaceView, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
        Button openRomButton = new Button(this);
        openRomButton.setText("ABRIR ROM (.z64)");
        openRomButton.setOnClickListener(view -> openRomPicker());
        FrameLayout.LayoutParams buttonParams = new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT,
                android.view.Gravity.TOP | android.view.Gravity.START);
        int margin = (int) (16 * getResources().getDisplayMetrics().density);
        buttonParams.setMargins(margin, margin, margin, margin);
        root.addView(openRomButton, buttonParams);
        Button copyLogsButton = new Button(this);
        copyLogsButton.setText("COPIAR LOGS");
        FrameLayout.LayoutParams logsParams = new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT,
                android.view.Gravity.TOP | android.view.Gravity.END);
        logsParams.setMargins(margin, margin, margin, margin);
        root.addView(copyLogsButton, logsParams);
        copyLogsButton.setOnClickListener(view -> copyDiagnosticLogs());
        cpuStatusView = new TextView(this);
        cpuStatusView.setText("M64plus pronto. Selecione uma ROM para iniciar o teste.");
        cpuStatusView.setTextColor(android.graphics.Color.WHITE);
        cpuStatusView.setTextSize(12);
        cpuStatusView.setPadding(margin, margin / 2, margin, margin / 2);
        cpuStatusView.setBackgroundColor(0x99000000);
        FrameLayout.LayoutParams statusParams = new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.WRAP_CONTENT,
                android.view.Gravity.BOTTOM);
        statusParams.setMargins(margin, 0, margin, margin + (int) (64 * getResources().getDisplayMetrics().density));
        root.addView(cpuStatusView, statusParams);
        root.setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
        setContentView(root);
    }
    private void copyDiagnosticLogs() {
        final String diagnostic;
        synchronized (nativeMachineLock) {
            diagnostic = nativeMachineHandle == 0L
                    ? "M64plus: máquina não inicializada."
                    : nativeGetDiagnosticLog(nativeMachineHandle);
        }
        String report = "M64plus Android diagnostic\\n" +
                "ROM iniciada: " + cartridgeBooted + "\\n" +
                "Status: " + (cpuStatusView == null ? "indisponível" : cpuStatusView.getText()) + "\\n" +
                (diagnostic == null ? "Diagnóstico nativo indisponível." : diagnostic) + "\n\n" +
                (nativeMachineHandle == 0L ? "" : nativeMachineBusDiagnostics(nativeMachineHandle));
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
                    if (loaded) booted = nativeBootCartridgeHle(nativeMachineHandle);
                }
                cartridgeBooted = loaded && booted;
                message = !loaded
                        ? "ROM inválida. Use uma ROM .z64 big-endian."
                        : (booted
                            ? "ROM carregada e boot HLE iniciado. A execução completa do jogo ainda está em desenvolvimento."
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

    private void startCpuExecution() {
        if (!cartridgeBooted || nativeMachineHandle == 0L || cpuExecutionRequested) return;
        cpuExecutionRequested = true;
        if (cpuStatusView != null) cpuStatusView.setText("Emulação em execução.");
        cpuExecutionThread = new Thread(() -> {
            while (cpuExecutionRequested) {
                final int executed;
                synchronized (nativeMachineLock) {
                    if (!cpuExecutionRequested || nativeMachineHandle == 0L) break;
                    executed = nativeRunCpuSlice(nativeMachineHandle, CPU_INSTRUCTIONS_PER_SLICE);
                    if (executed > 0) {
                        nativeRunRspSlice(nativeMachineHandle, 1024);
                        nativeRunRdpSlice(nativeMachineHandle, 256);
                    }
                }
                if (executed <= 0) {
                    cpuExecutionRequested = false;
                    runOnUiThread(() -> {
                        if (cpuStatusView != null) cpuStatusView.setText("Emulação pausada.");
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
    @Override protected void onPause() { stopCpuExecution(); if (glSurfaceView != null) glSurfaceView.onPause(); super.onPause(); }
    @Override protected void onResume() { super.onResume(); if (glSurfaceView != null) glSurfaceView.onResume(); if (cartridgeBooted) startCpuExecution(); }
}
