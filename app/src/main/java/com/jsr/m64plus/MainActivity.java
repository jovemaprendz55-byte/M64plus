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
    private static native boolean nativeResetMachine(long handle);
    private static native long nativeMachineCpuPc(long handle);
    private static native long[] nativeMachineCpuExceptionInfo(long handle);
    static native int[] nativeGetFramebufferSnapshot(long handle);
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
            while (cpuExecutionRequested) {
                final int executed;
                final long pc;
                final long[] exceptionInfo;
                synchronized (nativeMachineLock) {
                    if (!cpuExecutionRequested || nativeMachineHandle == 0L) break;
                    executed = nativeRunCpuSlice(nativeMachineHandle, CPU_INSTRUCTIONS_PER_SLICE);
                    if (executed > 0) {
                        nativeRunRspSlice(nativeMachineHandle, 1024);
                        nativeRunRdpSlice(nativeMachineHandle, 256);
                    }
                    pc = nativeMachineCpuPc(nativeMachineHandle);
                    exceptionInfo = nativeMachineCpuExceptionInfo(nativeMachineHandle);
                }
                if (executed > 0) {
                    totalInstructions += executed;
                }
                // A latched CPU exception must stop the Android execution loop immediately.
                // Otherwise later slices repeatedly execute the exception vector and hide
                // the original fault behind millions of additional instructions.
                if (exceptionInfo != null && exceptionInfo.length >= 9 && exceptionInfo[3] != 0L) {
                    final String diagnostic = "CPU parada por exceção: código=" + exceptionInfo[2]
                            + " | PC da falha=0x" + Long.toHexString(exceptionInfo[0])
                            + " | instrução=0x" + Long.toHexString(exceptionInfo[1])
                            + " | vetor=0x" + Long.toHexString(pc)
                            + " | EPC=0x" + Long.toHexString(exceptionInfo[5])
                            + " | Cause=0x" + Long.toHexString(exceptionInfo[4])
                            + " | Status=0x" + Long.toHexString(exceptionInfo[6])
                            + " | BadVAddr=0x" + Long.toHexString(exceptionInfo[7])
                            + " | endereço físico=0x" + Long.toHexString(exceptionInfo[8])
                            + formatCpuRegisterSnapshot(exceptionInfo);
                    Log.e(TAG, diagnostic);
                    runOnUiThread(() -> {
                        lastCpuDiagnostic = diagnostic;
                        if (cpuStatusView != null) cpuStatusView.setText(diagnostic);
                        if (copyDiagnosticButton != null) copyDiagnosticButton.setVisibility(View.VISIBLE);
                    });
                    cpuExecutionRequested = false;
                    break;
                }
                if (executed > 0) {
                    long now = SystemClock.uptimeMillis();
                    if (now - lastStatusUpdate >= 500L) {
                        final long displayedTotal = totalInstructions;
                        final long displayedPc = pc;
                        runOnUiThread(() -> {
                            if (cpuStatusView != null) {
                                String diagnostic = "CPU executando: " + displayedTotal
                                        + " instruções | PC=0x" + Long.toHexString(displayedPc)
                                        + " | imagem do jogo ainda não disponível";
                                if (exceptionInfo != null && exceptionInfo.length >= 9
                                        && exceptionInfo[3] != 0L) {
                                    diagnostic += "\\nÚltima exceção: código=" + exceptionInfo[2]
                                            + " | PC da falha=0x" + Long.toHexString(exceptionInfo[0])
                                            + " | instrução=0x" + Long.toHexString(exceptionInfo[1])
                                            + " | EPC=0x" + Long.toHexString(exceptionInfo[5])
                                            + " | Cause=0x" + Long.toHexString(exceptionInfo[4])
                                            + " | Status=0x" + Long.toHexString(exceptionInfo[6])
                                            + " | BadVAddr=0x" + Long.toHexString(exceptionInfo[7])
                                            + " | endereço físico da busca=0x" + Long.toHexString(exceptionInfo[8]);
                                }
                                cpuStatusView.setText(diagnostic);
                            }
                        });
                        lastStatusUpdate = now;
                    }
                }
                if (executed <= 0) {
                    final String diagnostic;
                    if (exceptionInfo != null && exceptionInfo.length >= 4 && exceptionInfo[3] != 0L) {
                        diagnostic = "CPU parou: exceção " + exceptionInfo[2]
                                + " | PC=0x" + Long.toHexString(exceptionInfo[0])
                                + " | instrução=0x" + Long.toHexString(exceptionInfo[1])
                                + " | vetor=0x" + Long.toHexString(pc);
                        Log.e(TAG, "CPU_EXCEPTION=code=" + exceptionInfo[2]
                                + "; faultPC=0x" + Long.toHexString(exceptionInfo[0])
                                + "; instruction=0x" + Long.toHexString(exceptionInfo[1])
                                + "; exceptionVectorPC=0x" + Long.toHexString(pc));
                    } else {
                        diagnostic = "CPU parou sem executar instrução | PC=0x"
                                + Long.toHexString(pc);
                        Log.w(TAG, "CPU_EXECUTION=STOPPED; no instruction executed; PC=0x"
                                + Long.toHexString(pc));
                    }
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

    private static String formatCpuRegisterSnapshot(long[] info) {
        if (info == null || info.length < 50 + 32 * 6) return "";

        // Keep the copyable diagnostic short: summarize only the TLB lookup
        // relevant to BadVAddr instead of dumping all GPRs and all TLB slots.
        long badAddress = info[7] & 0xFFFFFFFFL;
        long faultInstruction = info[1];
        int faultOpcode = (int) ((faultInstruction >>> 26) & 0x3F);
        int faultBaseRegister = (int) ((faultInstruction >>> 21) & 0x1F);
        int faultImmediate = (short) (faultInstruction & 0xFFFF);
        boolean isMemoryAccess = faultOpcode >= 0x20 && faultOpcode <= 0x3F;
        long effectiveAddress = isMemoryAccess
                ? info[9 + faultBaseRegister] + faultImmediate : badAddress;
        if (isMemoryAccess) badAddress = effectiveAddress & 0xFFFFFFFFL;
        long requestedVpn2 = badAddress & 0xFFFFE000L;
        long requestedAsid = info[41] & 0xFFL;
        int occupied = 0;
        int matching = -1;
        long matchingFlags = 0L;

        for (int i = 0; i < 32; i++) {
            int base = 50 + i * 7;
            if (info[base] == 0L) continue;
            occupied++;
            long vpn2 = info[base + 1] & 0xFFFFFFFFL;
            long pageMask = info[base + 2] & 0xFFFFFFFFL;
            long asid = info[base + 3] & 0xFFL;
            long flags = info[base + 6];
            long pageOffsetMask = (pageMask >>> 1) | 0xFFFL;
            long pairMask = (pageOffsetMask << 1) | 1L;
            boolean global = (flags & 16L) != 0L;
            if ((requestedVpn2 & ~pairMask) == (vpn2 & ~pairMask) &&
                    (global || asid == requestedAsid)) {
                matching = i;
                matchingFlags = flags;
            }
        }

        StringBuilder out = new StringBuilder();
        out.append('\n').append("t0=0x").append(Long.toHexString(info[17]))
           .append(" | t1=0x").append(Long.toHexString(info[18]))
           .append(" | t6=0x").append(Long.toHexString(info[24]));
        if (isMemoryAccess) {
            out.append(" | endereço efetivo=0x").append(Long.toHexString(effectiveAddress));
        }
        out.append('\n').append("Delay slot: ").append((info[4] & 0x80000000L) != 0L ? "SIM" : "NÃO");
        out.append(" | TLB: ").append(matching < 0 ? "MISS" : "ENTRADA ENCONTRADA");
        out.append(" | VPN2=0x").append(Long.toHexString(requestedVpn2));
        out.append(" | ASID=0x").append(Long.toHexString(requestedAsid));
        out.append(" | entradas ocupadas=").append(occupied);
        // When a translation misses, print every occupied slot so the log
        // reveals whether the required VPN2/ASID exists with valid page bits.
        if (matching < 0) {
            out.append('\n').append("Tabela TLB (índice | VPN2 | ASID | PageMask | PFN0/PFN1 | V/D/G):");
            for (int i = 0; i < 32; i++) {
                int base = 50 + i * 7;
                if (info[base] == 0L) continue;
                long flags = info[base + 6];
                out.append('\n').append(i)
                   .append(" VPN2=0x").append(Long.toHexString(info[base + 1] & 0xFFFFFFFFL))
                   .append(" ASID=0x").append(Long.toHexString(info[base + 3] & 0xFFL))
                   .append(" PM=0x").append(Long.toHexString(info[base + 2] & 0xFFFFFFFFL))
                   .append(" PFN0=0x").append(Long.toHexString(info[base + 4] & 0xFFFFFL))
                   .append(" PFN1=0x").append(Long.toHexString(info[base + 5] & 0xFFFFFL))
                   .append(" V0=").append((flags & 1L) != 0L ? 1 : 0)
                   .append(" V1=").append((flags & 2L) != 0L ? 1 : 0)
                   .append(" D0=").append((flags & 4L) != 0L ? 1 : 0)
                   .append(" D1=").append((flags & 8L) != 0L ? 1 : 0)
                   .append(" G=").append((flags & 16L) != 0L ? 1 : 0);
            }
        }
        if (matching >= 0) {
            out.append(" | índice=").append(matching)
               .append(" | PageMask=0x").append(Long.toHexString(info[50 + matching * 7 + 2]))
               .append(" | V0=").append((matchingFlags & 1L) != 0L ? 1 : 0)
               .append(" V1=").append((matchingFlags & 2L) != 0L ? 1 : 0)
               .append(" D0=").append((matchingFlags & 4L) != 0L ? 1 : 0)
               .append(" D1=").append((matchingFlags & 8L) != 0L ? 1 : 0);
        }

        final int historyOffset = 50 + 32 * 7;
        final int historyEntrySize = 7;
        int historyCount = (int) Math.max(0L, Math.min(8L, info[historyOffset]));
        if (historyCount == 0) {
            out.append('\n').append("Histórico TLB: nenhuma operação registrada");
        } else {
            String[] operationNames = {"?", "TLBP", "TLBR", "TLBWI", "TLBWR"};
            int first = Math.max(0, historyCount - 3);
            out.append('\n').append("Últimas operações TLB:");
            for (int i = first; i < historyCount; i++) {
                int base = historyOffset + 1 + i * historyEntrySize;
                int operation = (int) info[base];
                String name = operation > 0 && operation < operationNames.length
                        ? operationNames[operation] : "TLB?";
                out.append('\n').append(name)
                   .append(" PC=0x").append(Long.toHexString(info[base + 1]))
                   .append(" EH=0x").append(Long.toHexString(info[base + 2]))
                   .append(" EL0=0x").append(Long.toHexString(info[base + 3]))
                   .append(" EL1=0x").append(Long.toHexString(info[base + 4]))
                   .append(" Index=0x").append(Long.toHexString(info[base + 5]))
                   .append(" Random=0x").append(Long.toHexString(info[base + 6]));
            }
        }

        final int cp0HistoryOffset = historyOffset + 1 + 8 * historyEntrySize;
        int cp0Count = (int) Math.max(0L, Math.min(8L, info[cp0HistoryOffset]));
        if (cp0Count > 0) {
            String[] cp0Names = new String[32];
            cp0Names[0] = "Index";
            cp0Names[2] = "EntryLo0";
            cp0Names[3] = "EntryLo1";
            cp0Names[5] = "PageMask";
            cp0Names[6] = "Wired";
            cp0Names[10] = "EntryHi";
            int firstCp0 = Math.max(0, cp0Count - 4);
            out.append('\n').append("Últimas escritas CP0:");
            for (int i = firstCp0; i < cp0Count; i++) {
                int base = cp0HistoryOffset + 1 + i * 5;
                int register = (int) info[base + 1];
                String registerName = register >= 0 && register < cp0Names.length
                        && cp0Names[register] != null ? cp0Names[register] : "CP0[" + register + "]";
                out.append('\n').append(registerName)
                   .append(" PC=0x").append(Long.toHexString(info[base]))
                   .append(" rt=").append(info[base + 2])
                   .append(" origem=0x").append(Long.toHexString(info[base + 3]))
                   .append(" valor=0x").append(Long.toHexString(info[base + 4]));
            }
        }
        final int instructionHistoryOffset = cp0HistoryOffset + 1 + 8 * 5;
        int instructionCount = (int) Math.max(0L, Math.min(32L, info[instructionHistoryOffset]));
        if (instructionCount > 0) {
            int firstInstruction = Math.max(0, instructionCount - 24);
            out.append('\n').append("Últimas 24 instruções (PC | opcode | t0 | t1):");
            for (int i = firstInstruction; i < instructionCount; i++) {
                int base = instructionHistoryOffset + 1 + i * 7;
                out.append('\n').append("PC=0x").append(Long.toHexString(info[base]))
                   .append(" instr=0x").append(Long.toHexString(info[base + 1]))
                   .append(" t0=0x").append(Long.toHexString(info[base + 2]))
                   .append(" t1=0x").append(Long.toHexString(info[base + 3]))
                   .append(" v0=0x").append(Long.toHexString(info[base + 4]))
                   .append(" v1=0x").append(Long.toHexString(info[base + 5]))
                   .append(" a0=0x").append(Long.toHexString(info[base + 6]));
            }
        }
        return out.toString();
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
