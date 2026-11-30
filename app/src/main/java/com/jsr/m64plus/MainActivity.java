package com.jsr.m64plus;
import android.app.Activity;
import android.content.Intent;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.net.Uri;
import android.opengl.GLSurfaceView;
import android.os.Bundle;
import android.os.SystemClock;
import android.util.Log;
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
    private static final String TAG = "M64plus-Native";
    private static final int REQUEST_OPEN_ROM = 6401;
    private static final int MAX_ROM_BYTES = 64 * 1024 * 1024;
    static { System.loadLibrary("m64plus_native"); }
    private GLSurfaceView glSurfaceView;
    private TextView cpuStatusView;
    private Button copyDiagnosticButton;
    private Button enterTlbVectorButton;
    private String lastCpuDiagnostic = "";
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
    private static native boolean nativeMachineResumeTlbRefillHandler(long handle);
    private static native boolean nativeResetMachine(long handle);
    private static native long nativeMachineCpuPc(long handle);
    private static native String nativeMachineBusDiagnostics(long handle);
    private static native long[] nativeMachineCpuExceptionInfo(long handle);
    static native int[] nativeGetFramebufferSnapshot(long handle);
    static native String nativeGetFramebufferDiagnostic(long handle);
    private static native boolean nativeLoadCartridge(long handle, byte[] romData);
    private static native boolean nativeBootCartridgeHle(long handle);
    private static native int nativeRunCpuSlice(long handle, int instructionBudget);
    private static native int nativeRunRspSlice(long handle, int instructionBudget);
    private static native int nativeRunRdpSlice(long handle, int commandBudget);
    @Override protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        boolean memoryPassed = nativeRdramSelfTest();
        boolean cpuPassed = nativeCpuSelfTest();
        boolean branchPassed = nativeCpuBranchSelfTest();
        boolean memoryCpuPassed = nativeCpuMemorySelfTest();
        boolean cp0Passed = nativeCp0SelfTest();
        boolean exceptionIntegrationPassed = nativeCpuExceptionIntegrationSelfTest();
        boolean tlbInstructionsPassed = nativeCpuTlbInstructionSelfTest();
        boolean tlbTranslationPassed = nativeCpuTlbTranslationSelfTest();
        boolean tlbProtectionPassed = nativeCpuTlbProtectionSelfTest();
        boolean busPassed = nativeBusSelfTest();
        boolean cpuBusPassed = nativeCpuBusIntegrationSelfTest();
        boolean miInterruptPassed = nativeCpuMiInterruptSelfTest();
        boolean rspMachinePassed = nativeRspMachineSelfTest();
        Log.i(TAG, "RDRAM 8 MiB self-test: " + (memoryPassed ? "PASS" : "FAIL"));
        Log.i(TAG, "MIPS CPU instruction self-test: " + (cpuPassed ? "PASS" : "FAIL"));
        Log.i(TAG, "MIPS branch/delay-slot self-test: " + (branchPassed ? "PASS" : "FAIL"));
        Log.i(TAG, "MIPS load/store self-test: " + (memoryCpuPassed ? "PASS" : "FAIL"));
        Log.i(TAG, "CP0 exception/timer self-test: " + (cp0Passed ? "PASS" : "FAIL"));
        Log.i(TAG, "CPU/CP0 exception integration self-test: " + (exceptionIntegrationPassed ? "PASS" : "FAIL"));
        Log.i(TAG, "MIPS TLB instruction self-test: " + (tlbInstructionsPassed ? "PASS" : "FAIL"));
        Log.i(TAG, "CPU virtual TLB translation self-test: " + (tlbTranslationPassed ? "PASS" : "FAIL"));
        Log.i(TAG, "CPU TLB page-protection self-test: " + (tlbProtectionPassed ? "PASS" : "FAIL"));
        Log.i(TAG, "N64 physical bus / SP memory self-test: " + (busPassed ? "PASS" : "FAIL"));
        Log.i(TAG, "MIPS CPU + physical bus integration self-test: " + (cpuBusPassed ? "PASS" : "FAIL"));
        Log.i(TAG, "MI hardware interrupt / CP0 delivery self-test: " + (miInterruptPassed ? "PASS" : "FAIL"));
        Log.i(TAG, "MIPS CPU + RSP shared-machine self-test: " + (rspMachinePassed ? "PASS" : "FAIL"));
        nativeMachineHandle = nativeCreateMachine();
        if (nativeMachineHandle != 0L) {
            Log.i(TAG, "Persistent N64Machine: CREATED; CPU_PC=0x" + Long.toHexString(nativeMachineCpuPc(nativeMachineHandle)));
        } else {
            Log.e(TAG, "Persistent N64Machine: CREATE_FAILED");
        }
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
        copyDiagnosticButton = new Button(this);
        copyDiagnosticButton.setText("COPIAR DIAGNÓSTICO");
        copyDiagnosticButton.setVisibility(View.GONE);
        copyDiagnosticButton.setOnClickListener(view -> copyCpuDiagnostic());
        FrameLayout.LayoutParams copyParams = new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT,
                android.view.Gravity.BOTTOM | android.view.Gravity.END);
        copyParams.setMargins(margin, 0, margin, margin);
        root.addView(copyDiagnosticButton, copyParams);
        enterTlbVectorButton = new Button(this);
        enterTlbVectorButton.setText("CONTINUAR VETOR DE EXCEÇÃO");
        enterTlbVectorButton.setVisibility(View.GONE);
        enterTlbVectorButton.setOnClickListener(view -> enterExceptionVector());
        FrameLayout.LayoutParams vectorParams = new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT,
                android.view.Gravity.BOTTOM | android.view.Gravity.END);
        vectorParams.setMargins(margin, 0, margin, margin + (int) (64 * getResources().getDisplayMetrics().density));
        root.addView(enterTlbVectorButton, vectorParams);
        root.setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
        setContentView(root);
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
                Log.i(TAG, "Cartridge load: " + (loaded ? "SUCCESS" : "REJECTED") +
                        "; HLE boot=" + (booted ? "SUCCESS" : "FAILED") +
                        "; bytes=" + romData.length);
            } catch (IOException exception) {
                message = "Erro ao abrir ROM: " + exception.getMessage();
                Log.e(TAG, message, exception);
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
        cpuExecutionThread = new Thread(() -> {
            Log.i(TAG, "CPU_EXECUTION=STARTED; slice=" + CPU_INSTRUCTIONS_PER_SLICE);
            long totalInstructions = 0L;
            long lastStatusUpdate = SystemClock.uptimeMillis();
            long previousSlicePc = Long.MIN_VALUE;
            int repeatedPcSlices = 0;
            while (cpuExecutionRequested) {
                final int executed;
                final long pc;
                final long[] exceptionInfo;
                final String busDiagnostic;
                synchronized (nativeMachineLock) {
                    if (!cpuExecutionRequested || nativeMachineHandle == 0L) break;
                    executed = nativeRunCpuSlice(nativeMachineHandle, CPU_INSTRUCTIONS_PER_SLICE);
                    if (executed > 0) {
                        nativeRunRspSlice(nativeMachineHandle, 1024);
                        nativeRunRdpSlice(nativeMachineHandle, 256);
                    }
                    pc = nativeMachineCpuPc(nativeMachineHandle);
                    exceptionInfo = nativeMachineCpuExceptionInfo(nativeMachineHandle);
                    busDiagnostic = nativeMachineBusDiagnostics(nativeMachineHandle);
                }
                final boolean hasException = exceptionInfo != null &&
                        exceptionInfo.length >= 50 && exceptionInfo[3] != 0L &&
                        exceptionInfo[49] != 0L;
                if (hasException) {
                    // Automatically continue through the architectural TLB refill
                    // vector. The halt remains armed, so a later fault in the handler
                    // or guest code will still stop and produce a diagnostic.
                    if (exceptionInfo[48] != 0L && exceptionInfo[49] != 0L) {
                        boolean resumed;
                        synchronized (nativeMachineLock) {
                            resumed = nativeMachineHandle != 0L &&
                                    nativeMachineResumeTlbRefillHandler(nativeMachineHandle);
                        }
                        if (resumed) {
                            totalInstructions += Math.max(0, executed);
                            Log.i(TAG, "TLB_REFILL_AUTO_RESUMED; vector PC=0x" +
                                    Long.toHexString(pc));
                            if (enterTlbVectorButton != null) {
                                runOnUiThread(() -> enterTlbVectorButton.setVisibility(View.GONE));
                            }
                            continue;
                        }
                    }
                    final String diagnostic = "CPU PARADA: exceção " + exceptionInfo[2]
                            + " | PC da falha=0x" + Long.toHexString(exceptionInfo[0])
                            + " | instrução=0x" + Long.toHexString(exceptionInfo[1])
                            + " | EPC=0x" + Long.toHexString(exceptionInfo[5])
                            + " | Cause=0x" + Long.toHexString(exceptionInfo[4])
                            + " | Status=0x" + Long.toHexString(exceptionInfo[6])
                            + " | BadVAddr=0x" + Long.toHexString(exceptionInfo[7])
                            + " | endereço físico=0x" + Long.toHexString(exceptionInfo[8])
                            + formatCpuRegisterSnapshot(exceptionInfo);
                    Log.e(TAG, "CPU_EXCEPTION_STOPPED; " + diagnostic);
                    runOnUiThread(() -> {
                        lastCpuDiagnostic = diagnostic;
                        if (cpuStatusView != null) cpuStatusView.setText(diagnostic);
                        if (copyDiagnosticButton != null)
                            copyDiagnosticButton.setVisibility(View.VISIBLE);
                        if (enterTlbVectorButton != null)
                            enterTlbVectorButton.setVisibility(View.VISIBLE);
                    });
                    cpuExecutionRequested = false;
                    break;
                }

                // Detect a guest CPU that keeps retiring instructions but returns
                // to the exact same PC at every slice boundary. This catches
                // tight guest wait loops that do not raise a MIPS exception.
                if (executed > 0) {
                    if (pc == previousSlicePc) repeatedPcSlices++;
                    else repeatedPcSlices = 0;
                    previousSlicePc = pc;
                    if (repeatedPcSlices >= 32) {
                        final String diagnostic = "CPU PARADA: PC repetido (possível loop de espera ou travamento) | PC=0x"
                                + Long.toHexString(pc) + " | instruções executadas=" + totalInstructions
                                + "\n" + formatRecentInstructionTrace(exceptionInfo)
                                + "\n" + busDiagnostic;
                        Log.e(TAG, "CPU_REPEAT_PC_STOPPED; " + diagnostic.replace("\n", " "));
                        runOnUiThread(() -> {
                            lastCpuDiagnostic = diagnostic;
                            if (cpuStatusView != null) cpuStatusView.setText(diagnostic);
                            if (copyDiagnosticButton != null)
                                copyDiagnosticButton.setVisibility(View.VISIBLE);
                        });
                        cpuExecutionRequested = false;
                        break;
                    }
                }

                if (executed > 0) {
                    totalInstructions += executed;
                    long now = SystemClock.uptimeMillis();
                    if (now - lastStatusUpdate >= 500L) {
                        final long displayedTotal = totalInstructions;
                        final long displayedPc = pc;
                        final String instructionTrace = formatRecentInstructionTrace(exceptionInfo);
                        final String diagnostic = "CPU executando: " + displayedTotal
                                + " instruções | PC=0x" + Long.toHexString(displayedPc)
                                + " | imagem do jogo ainda não disponível"
                                + instructionTrace;
                        lastCpuDiagnostic = diagnostic;
                        Log.i(TAG, "CPU_TRACE; " + diagnostic.replace('\n', ' '));
                        runOnUiThread(() -> {
                            if (cpuStatusView != null) cpuStatusView.setText(diagnostic);
                            if (copyDiagnosticButton != null)
                                copyDiagnosticButton.setVisibility(View.VISIBLE);
                        });
                        lastStatusUpdate = now;
                    }
                }

                if (executed <= 0) {
                    final String diagnostic = "CPU parou sem executar instrução | PC=0x"
                            + Long.toHexString(pc);
                    Log.w(TAG, "CPU_EXECUTION=STOPPED; no instruction executed; PC=0x"
                            + Long.toHexString(pc));
                    runOnUiThread(() -> {
                        if (cpuStatusView != null) cpuStatusView.setText(diagnostic);
                    });
                    cpuExecutionRequested = false;
                    break;
                }
                try {
                    Thread.sleep(1L);
                } catch (InterruptedException interrupted) {
                    Thread.currentThread().interrupt();
                    break;
                }
            }
            Log.i(TAG, "CPU_EXECUTION=EXITED");
        }, "M64plus-CPU");
        cpuExecutionThread.start();
    }

    // The normal-running screen used to show only an instruction count and a sampled PC.
    // Include the real retired-instruction ring buffer so a stable/repeating PC can be diagnosed
    // without asking the user to reproduce an exception.
    private static String formatRecentInstructionTrace(long[] info) {
        final int tlbEntryOffset = 50;
        final int tlbEntryValues = 7;
        final int tlbHistoryOffset = tlbEntryOffset + 32 * tlbEntryValues;
        // Each native TLB history record contains 8 longs, not 7.
        // Keep the Java offsets in sync with nativeMachineCpuExceptionInfo().
        final int tlbHistoryEntryValues = 8;
        final int cp0HistoryOffset = tlbHistoryOffset + 1 + 64 * tlbHistoryEntryValues;
        final int instructionHistoryOffset = cp0HistoryOffset + 1 + 32 * 5;
        if (info == null || info.length <= instructionHistoryOffset) return "\nHistórico de instruções indisponível.";
        int count = (int) Math.max(0L, Math.min(64L, info[instructionHistoryOffset]));
        if (count == 0) return "\nNenhuma instrução registrada ainda.";
        int first = Math.max(0, count - 12);
        StringBuilder out = new StringBuilder("\nÚltimas instruções executadas:");
        for (int i = first; i < count; i++) {
            int base = instructionHistoryOffset + 1 + i * 9;
            if (base + 8 >= info.length) break;
            out.append("\nPC=0x").append(Long.toHexString(info[base]))
               .append(" instr=0x").append(Long.toHexString(info[base + 1]))
               .append(" t0=0x").append(Long.toHexString(info[base + 2]))
               .append(" t1=0x").append(Long.toHexString(info[base + 3]))
               .append(" v0=0x").append(Long.toHexString(info[base + 4]))
               .append(" v1=0x").append(Long.toHexString(info[base + 5]))
               .append(" a0=0x").append(Long.toHexString(info[base + 6]))
                   .append(" k0=0x").append(Long.toHexString(info[base + 7]))
                   .append(" k1=0x").append(Long.toHexString(info[base + 8]));
        }
        // TLB/CP0 histories are already captured natively. Show their latest
        // operations during normal execution to determine whether the guest
        // actually loads the page-table values into the hardware TLB.
        int tlbOperationCount = (int) Math.max(0L,
                Math.min(64L, info[tlbHistoryOffset]));
        int firstTlbOperation = Math.max(0, tlbOperationCount - 8);
        out.append("\nOperações recentes da TLB (1=TLBP, 2=TLBR, 3=TLBWI, 4=TLBWR):");
        for (int i = firstTlbOperation; i < tlbOperationCount; i++) {
            int base = tlbHistoryOffset + 1 + i * 8;
            if (base + 6 >= info.length) break;
            out.append("\nop=").append(info[base])
               .append(" PC=0x").append(Long.toHexString(info[base + 1]))
               .append(" EntryHi=0x").append(Long.toHexString(info[base + 2]))
               .append(" Lo0=0x").append(Long.toHexString(info[base + 3]))
               .append(" Lo1=0x").append(Long.toHexString(info[base + 4]))
               .append(" Index=0x").append(Long.toHexString(info[base + 5]));
        }
        int cp0WriteCount = (int) Math.max(0L,
                Math.min(32L, info[cp0HistoryOffset]));
        int firstCp0Write = Math.max(0, cp0WriteCount - 6);
        out.append("\nGravações CP0 recentes:");
        for (int i = firstCp0Write; i < cp0WriteCount; i++) {
            int base = cp0HistoryOffset + 1 + i * 5;
            if (base + 4 >= info.length) break;
            out.append("\nPC=0x").append(Long.toHexString(info[base]))
               .append(" reg=").append(info[base + 1])
               .append(" origem=$").append(info[base + 2])
               .append(" valor=0x").append(Long.toHexString(info[base + 3]))
               .append(" resultado=0x").append(Long.toHexString(info[base + 4]));
        }
        // The native diagnostic array already carries the writes that touched
        // the two suspect page-table words (0x5DBF0/0x5DBF4). Surface them
        // during normal execution so the guest instruction that produced an
        // invalid PTE can be identified without waiting for another exception.
        final int memoryWriteEntryValues = 10 + 16 * 14;
        final int memoryWriteHistoryOffset = instructionHistoryOffset + 1 + 64 * 9
                + 18;
        if (info.length > memoryWriteHistoryOffset) {
            int writeCount = (int) Math.max(0L,
                    Math.min(16L, info[memoryWriteHistoryOffset]));
            int firstWrite = Math.max(0, writeCount - 8);
            if (writeCount > 0) {
                out.append("\nEscritas recentes na tabela de páginas:");
                for (int i = firstWrite; i < writeCount; i++) {
                    int base = memoryWriteHistoryOffset + 1 + i * memoryWriteEntryValues;
                    if (base + 8 >= info.length) break;
                    out.append("\nPC=0x").append(Long.toHexString(info[base]))
                       .append(" instr=0x").append(Long.toHexString(info[base + 1]))
                       .append(" virtual=0x").append(Long.toHexString(info[base + 2]))
                       .append(" física=0x").append(Long.toHexString(info[base + 3]))
                       .append(" PTE=0x").append(Long.toHexString(info[base + 4]))
                       .append(" base(r").append(info[base + 5]).append(")=0x")
                       .append(Long.toHexString(info[base + 7]))
                       .append(" fonte(r").append(info[base + 6]).append(")=0x")
                       .append(Long.toHexString(info[base + 8]));
                }
            } else {
                out.append("\nNenhuma escrita registrada nas PTEs observadas.");
            }
        }
        final int refillHistoryOffset = memoryWriteHistoryOffset + 1 + 16 * memoryWriteEntryValues;
        if (info.length > refillHistoryOffset) {
            int refillCount = (int) Math.max(0L,
                    Math.min(128L, info[refillHistoryOffset]));
            out.append("\nInstruções capturadas após entrada no vetor real de refill TLB:");
            int firstRefill = Math.max(0, refillCount - 64);
            for (int i = firstRefill; i < refillCount; i++) {
                int base = refillHistoryOffset + 1 + i * 14;
                if (base + 13 >= info.length) break;
                out.append("\nPC=0x").append(Long.toHexString(info[base]))
                   .append(" instr=0x").append(Long.toHexString(info[base + 1]))
                   .append(" t0=0x").append(Long.toHexString(info[base + 2]))
                   .append(" t1=0x").append(Long.toHexString(info[base + 3]))
                   .append(" v0=0x").append(Long.toHexString(info[base + 4]))
                   .append(" v1=0x").append(Long.toHexString(info[base + 5]))
                   .append(" a0=0x").append(Long.toHexString(info[base + 6]))
                   .append(" t2=0x").append(Long.toHexString(info[base + 9]))
                   .append(" t8=0x").append(Long.toHexString(info[base + 10]))
                   .append(" sp=0x").append(Long.toHexString(info[base + 11]))
                   .append(" ra=0x").append(Long.toHexString(info[base + 12]))
                   .append(" a1=0x").append(Long.toHexString(info[base + 13]));
            }
        }
        final int memoryReadHistoryOffset = refillHistoryOffset + 1 + 128 * 14;
        if (info.length > memoryReadHistoryOffset) {
            int readCount = (int) Math.max(0L,
                    Math.min(128L, info[memoryReadHistoryOffset]));
            out.append("\nLeituras feitas pelo handler de refill TLB:");
            int firstRead = Math.max(0, readCount - 64);
            for (int i = firstRead; i < readCount; i++) {
                int base = memoryReadHistoryOffset + 1 + i * 8;
                if (base + 7 >= info.length) break;
                out.append("\nPC=0x").append(Long.toHexString(info[base]))
                   .append(" instr=0x").append(Long.toHexString(info[base + 1]))
                   .append(" virtual=0x").append(Long.toHexString(info[base + 2]))
                   .append(" física=0x").append(Long.toHexString(info[base + 3]))
                   .append(" base(r").append(info[base + 4]).append(")=0x")
                   .append(Long.toHexString(info[base + 5]))
                   .append(" destino(r").append(info[base + 6]).append(")=0x")
                   .append(Long.toHexString(info[base + 7]));
            }
        }
        return out.toString();
    }

    private static String formatCpuRegisterSnapshot(long[] info) {
        final int tlbEntryOffset = 50;
        final int tlbEntryValues = 7;
        final int tlbHistoryOffset = tlbEntryOffset + 32 * tlbEntryValues;
        final int tlbHistoryEntryValues = 8;
        final int cp0HistoryOffset = tlbHistoryOffset + 1 + 64 * tlbHistoryEntryValues;
        final int cp0HistoryEntryValues = 5;
        final int instructionHistoryOffset = cp0HistoryOffset + 1 + 32 * cp0HistoryEntryValues;
        if (info == null || info.length < instructionHistoryOffset + 1) return "";

        long badAddress = info[7] & 0xFFFFFFFFL;
        long requestedVpn2 = badAddress & 0xFFFFE000L;
        long requestedAsid = info[41] & 0xFFL;
        int occupied = 0;
        int validEntries = 0;
        int matching = -1;
        int matchingPage = -1;
        boolean matchingPageValid = false;

        StringBuilder out = new StringBuilder();
        out.append("\nRegistradores: AT=0x").append(Long.toHexString(info[10]))
           .append(" | T0=0x").append(Long.toHexString(info[17]))
           .append(" | T1=0x").append(Long.toHexString(info[18]))
           .append(" | T9=0x").append(Long.toHexString(info[34]))
           .append(" | SP=0x").append(Long.toHexString(info[38]))
           .append(" | RA=0x").append(Long.toHexString(info[40]));
        out.append("\nDelay slot: ").append((info[4] & 0x80000000L) != 0L ? "SIM" : "NÃO")
           .append(" | TLB: ");
        for (int i = 0; i < 32; i++) {
            int base = tlbEntryOffset + i * tlbEntryValues;
            if (info[base] == 0L) continue;
            occupied++;
            long vpn2 = info[base + 1] & 0xFFFFFFFFL;
            long pageMask = info[base + 2] & 0xFFFFFFFFL;
            long asid = info[base + 3] & 0xFFL;
            long flags = info[base + 6];
            if ((flags & 3L) != 0L) validEntries++;
            long pageOffsetMask = (pageMask >>> 1) | 0xFFFL;
            long pairMask = (pageOffsetMask << 1) | 1L;
            boolean global = (flags & 16L) != 0L;
            if ((badAddress & ~pairMask) == (vpn2 & ~pairMask) &&
                    (global || asid == requestedAsid)) {
                matching = i;
                matchingPage = (badAddress & (pageOffsetMask + 1L)) != 0L ? 1 : 0;
                matchingPageValid = (flags & (1L << matchingPage)) != 0L;
            }
        }
        out.append(matching < 0 ? "MISS" :
                   (matchingPageValid ? "MATCH VÁLIDO" : "MATCH INVÁLIDO"))
           .append(" | página=").append(matchingPage == 0 ? "PAR" : matchingPage == 1 ? "ÍMPAR" : "N/A")
           .append(" | VPN2=0x").append(Long.toHexString(requestedVpn2))
           .append(" | ASID=0x").append(Long.toHexString(requestedAsid))
           .append(" | válidas=").append(validEntries).append("/").append(occupied);

        out.append("\nEntradas TLB ocupadas:");
        for (int i = 0; i < 32; i++) {
            int base = tlbEntryOffset + i * tlbEntryValues;
            if (info[base] == 0L) continue;
            long flags = info[base + 6];
            out.append("\nTLB[").append(i).append("] VPN2=0x")
               .append(Long.toHexString(info[base + 1]))
               .append(" PageMask=0x").append(Long.toHexString(info[base + 2]))
               .append(" ASID=0x").append(Long.toHexString(info[base + 3]))
               .append(" PFN0=0x").append(Long.toHexString(info[base + 4]))
               .append(" PFN1=0x").append(Long.toHexString(info[base + 5]))
               .append(" V0=").append((flags & 1L) != 0L ? 1 : 0)
               .append(" V1=").append((flags & 2L) != 0L ? 1 : 0)
               .append(" D0=").append((flags & 4L) != 0L ? 1 : 0)
               .append(" D1=").append((flags & 8L) != 0L ? 1 : 0)
               .append(" G=").append((flags & 16L) != 0L ? 1 : 0);
        }

        int tlbOps = (int) Math.max(0L, Math.min(64L, info[tlbHistoryOffset]));
        out.append("\nÚltimas operações TLB:");
        for (int i = 0; i < tlbOps; i++) {
            int base = tlbHistoryOffset + 1 + i * tlbHistoryEntryValues;
            out.append("\nop=").append(info[base])
               .append(" PC=0x").append(Long.toHexString(info[base + 1]))
               .append(" EntryHi=0x").append(Long.toHexString(info[base + 2]))
               .append(" Lo0=0x").append(Long.toHexString(info[base + 3]))
               .append(" Lo1=0x").append(Long.toHexString(info[base + 4]))
               .append(" Index=0x").append(Long.toHexString(info[base + 5]))
               .append(" Random=0x").append(Long.toHexString(info[base + 6]))
               .append(" PageMask=0x").append(Long.toHexString(info[base + 7]));
        }

        int cp0Writes = (int) Math.max(0L, Math.min(32L, info[cp0HistoryOffset]));
        out.append("\nÚltimas gravações CP0:");
        for (int i = 0; i < cp0Writes; i++) {
            int base = cp0HistoryOffset + 1 + i * cp0HistoryEntryValues;
            out.append("\nPC=0x").append(Long.toHexString(info[base]))
               .append(" reg=").append(info[base + 1])
               .append(" origem=$").append(info[base + 2])
               .append(" valor=0x").append(Long.toHexString(info[base + 3]))
               .append(" resultado=0x").append(Long.toHexString(info[base + 4]));
        }

        int instructionCount = (int) Math.max(0L,
                Math.min(64L, info[instructionHistoryOffset]));
        if (instructionCount > 0) {
            int firstInstruction = Math.max(0, instructionCount - 64);
            out.append("\nÚltimas ").append(instructionCount - firstInstruction)
               .append(" instruções (PC, registradores):");
            for (int i = firstInstruction; i < instructionCount; i++) {
                int base = instructionHistoryOffset + 1 + i * 9;
                out.append("\n0x").append(Long.toHexString(info[base]))
                   .append(" instr=0x").append(Long.toHexString(info[base + 1]))
                   .append(" t0=0x").append(Long.toHexString(info[base + 2]))
                   .append(" t1=0x").append(Long.toHexString(info[base + 3]))
                   .append(" v0=0x").append(Long.toHexString(info[base + 4]))
                   .append(" v1=0x").append(Long.toHexString(info[base + 5]))
                   .append(" a0=0x").append(Long.toHexString(info[base + 6]))
                   .append(" k0=0x").append(Long.toHexString(info[base + 7]))
                   .append(" k1=0x").append(Long.toHexString(info[base + 8]));
            }
        }

        final int bootProbeBase = instructionHistoryOffset + 1 + 64 * 9;
        if (info.length >= bootProbeBase + 18) {
            out.append("\nComparação ROM/RDRAM (sonda TLB):")
               .append("\nEntryPoint=0x").append(Long.toHexString(info[bootProbeBase]))
               .append(" | entrada física=0x").append(Long.toHexString(info[bootProbeBase + 1]))
               .append(" | payload=0x").append(Long.toHexString(info[bootProbeBase + 2]))
               .append("\n0x5DBF0: ROM offset=0x")
               .append(Long.toHexString(info[bootProbeBase + 3]))
               .append(" | RDRAM=0x").append(Long.toHexString(info[bootProbeBase + 4]))
               .append(" | ROM=0x").append(Long.toHexString(info[bootProbeBase + 5]))
               .append("\n0x5DBF4: ROM offset=0x")
               .append(Long.toHexString(info[bootProbeBase + 6]))
               .append(" | RDRAM=0x").append(Long.toHexString(info[bootProbeBase + 7] & 0xFFFFFFFFL))
               .append(" | ROM=0x").append(Long.toHexString((info[bootProbeBase + 7] >>> 32) & 0xFFFFFFFFL))
               .append("\nPonteiro da tabela em 0x5E4A4=0x").append(Long.toHexString(info[bootProbeBase + 8]))
               .append("\nPTEs vizinhas: 0x5DBE8=0x").append(Long.toHexString(info[bootProbeBase + 9]))
               .append(" 0x5DBEC=0x").append(Long.toHexString(info[bootProbeBase + 10]))
               .append(" 0x5DBF8=0x").append(Long.toHexString(info[bootProbeBase + 11]))
               .append(" 0x5DBFC=0x").append(Long.toHexString(info[bootProbeBase + 12]))
               .append(" 0x5DC00=0x").append(Long.toHexString(info[bootProbeBase + 13]))
               .append(" 0x5DC04=0x").append(Long.toHexString(info[bootProbeBase + 14]))
               .append(" 0x5DC08=0x").append(Long.toHexString(info[bootProbeBase + 15]))
               .append(" 0x5DC0C=0x").append(Long.toHexString(info[bootProbeBase + 16]))
               .append(" 0x5DC10=0x").append(Long.toHexString(info[bootProbeBase + 17]));
        }
        final int memoryWriteEntryValues = 10 + 16 * 14;
        final int writeBase = instructionHistoryOffset + 1 + 64 * 9 + 18;
        if (info.length >= writeBase + 1) {
            int writes = (int) Math.max(0L, Math.min(16L, info[writeBase]));
            out.append("\nGravações da CPU na região da tabela de páginas (0x5DB00–0x5DC40):");
            if (writes == 0) out.append("\nNenhuma gravação da CPU registrada nessa região.");
            for (int i = 0; i < writes; i++) {
                int base = writeBase + 1 + i * memoryWriteEntryValues;
                out.append("\nPC=0x").append(Long.toHexString(info[base]))
                   .append(" instr=0x").append(Long.toHexString(info[base + 1]))
                   .append(" virtual=0x").append(Long.toHexString(info[base + 2]))
                   .append(" físico=0x").append(Long.toHexString(info[base + 3]))
                   .append(" palavra após gravação=0x").append(Long.toHexString(info[base + 4]))
                   .append(" base=$").append(info[base + 5])
                   .append(" valorBase=0x").append(Long.toHexString(info[base + 7]))
                   .append(" fonte=$").append(info[base + 6])
                   .append(" valorFonte=0x").append(Long.toHexString(info[base + 8]));
                int contextCount = (int) Math.max(0L,
                        Math.min(16L, info[base + 9]));
                out.append("\n  Contexto capturado no instante do SW (")
                   .append(contextCount).append(" instruções):");
                for (int k = 0; k < contextCount; k++) {
                    int ctx = base + 10 + k * 14;
                    if (ctx + 13 >= info.length) break;
                    out.append("\n  PC=0x").append(Long.toHexString(info[ctx]))
                       .append(" instr=0x").append(Long.toHexString(info[ctx + 1]))
                       .append(" t0=0x").append(Long.toHexString(info[ctx + 2]))
                       .append(" t1=0x").append(Long.toHexString(info[ctx + 3]))
                       .append(" v0=0x").append(Long.toHexString(info[ctx + 4]))
                       .append(" v1=0x").append(Long.toHexString(info[ctx + 5]))
                       .append(" a0=0x").append(Long.toHexString(info[ctx + 6]))
                       .append(" k0=0x").append(Long.toHexString(info[ctx + 7]))
                       .append(" k1=0x").append(Long.toHexString(info[ctx + 8]))
                       .append(" t2=0x").append(Long.toHexString(info[ctx + 9]))
                       .append(" t8=0x").append(Long.toHexString(info[ctx + 10]))
                       .append(" sp=0x").append(Long.toHexString(info[ctx + 11]))
                       .append(" ra=0x").append(Long.toHexString(info[ctx + 12]))
                       .append(" a1=0x").append(Long.toHexString(info[ctx + 13]));
                }
            }
        }
        // Keep the guest refill-handler instructions visible in the exception report.
        // Without this section, the 0x70019000 handler path is hidden by the general trace.
        final int memoryWriteHistoryOffset = instructionHistoryOffset + 1 + 64 * 9 + 18;
        final int refillHistoryOffset = memoryWriteHistoryOffset + 1 + 16 * memoryWriteEntryValues;
        if (info.length > refillHistoryOffset) {
            int refillCount = (int) Math.max(0L,
                    Math.min(128L, info[refillHistoryOffset]));
            out.append("\nInstruções capturadas após entrada no vetor real de refill TLB:");
            int firstRefill = Math.max(0, refillCount - 64);
            for (int i = firstRefill; i < refillCount; i++) {
                int base = refillHistoryOffset + 1 + i * 14;
                if (base + 13 >= info.length) break;
                out.append("\nPC=0x").append(Long.toHexString(info[base]))
                   .append(" instr=0x").append(Long.toHexString(info[base + 1]))
                   .append(" t0=0x").append(Long.toHexString(info[base + 2]))
                   .append(" t1=0x").append(Long.toHexString(info[base + 3]))
                   .append(" v0=0x").append(Long.toHexString(info[base + 4]))
                   .append(" v1=0x").append(Long.toHexString(info[base + 5]))
                   .append(" a0=0x").append(Long.toHexString(info[base + 6]))
                   .append(" t2=0x").append(Long.toHexString(info[base + 9]))
                   .append(" t8=0x").append(Long.toHexString(info[base + 10]))
                   .append(" sp=0x").append(Long.toHexString(info[base + 11]))
                   .append(" ra=0x").append(Long.toHexString(info[base + 12]))
                   .append(" a1=0x").append(Long.toHexString(info[base + 13]));
            }
        }
        // Show the actual memory values loaded by the refill handler.
        // These are the source values written to EntryLo0/EntryLo1 before TLBWR.
        final int memoryReadHistoryOffset = refillHistoryOffset + 1 + 128 * 14;
        if (info.length > memoryReadHistoryOffset) {
            int readCount = (int) Math.max(0L,
                    Math.min(128L, info[memoryReadHistoryOffset]));
            out.append("\nLeituras feitas pelo handler de refill TLB:");
            int firstRead = Math.max(0, readCount - 64);
            for (int i = firstRead; i < readCount; i++) {
                int base = memoryReadHistoryOffset + 1 + i * 8;
                if (base + 7 >= info.length) break;
                out.append("\nPC=0x").append(Long.toHexString(info[base]))
                   .append(" instr=0x").append(Long.toHexString(info[base + 1]))
                   .append(" virtual=0x").append(Long.toHexString(info[base + 2]))
                   .append(" física=0x").append(Long.toHexString(info[base + 3]))
                   .append(" base(r").append(info[base + 4]).append(")=0x")
                   .append(Long.toHexString(info[base + 5]))
                   .append(" destino(r").append(info[base + 6]).append(")=0x")
                   .append(Long.toHexString(info[base + 7]));
            }
            if (readCount == 0) {
                out.append("\nNenhuma leitura registrada durante o vetor.");
            }
        }
        return out.toString();
    }

    private void enterExceptionVector() {
        boolean resumed;
        synchronized (nativeMachineLock) {
            resumed = nativeMachineHandle != 0L &&
                    nativeMachineResumeTlbRefillHandler(nativeMachineHandle);
        }
        if (!resumed) {
            Toast.makeText(this, "Não foi possível continuar a partir desta exceção.", Toast.LENGTH_LONG).show();
            return;
        }
        if (enterTlbVectorButton != null)
            enterTlbVectorButton.setVisibility(View.GONE);
        if (cpuStatusView != null)
            cpuStatusView.setText("Vetor de exceção retomado. A CPU vai parar novamente se ocorrer outra exceção.");
        startCpuExecution();
    }

    private void copyCpuDiagnostic() {
        if (lastCpuDiagnostic == null || lastCpuDiagnostic.isEmpty()) {
            Toast.makeText(this, "Nenhum diagnóstico disponível.", Toast.LENGTH_SHORT).show();
            return;
        }
        ClipboardManager clipboard = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
        if (clipboard == null) {
            Toast.makeText(this, "Não foi possível acessar a área de transferência.", Toast.LENGTH_SHORT).show();
            return;
        }
        clipboard.setPrimaryClip(ClipData.newPlainText("M64plus diagnóstico da CPU", lastCpuDiagnostic));
        Toast.makeText(this, "Diagnóstico copiado. Cole a mensagem aqui no ChatGPT.", Toast.LENGTH_LONG).show();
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
