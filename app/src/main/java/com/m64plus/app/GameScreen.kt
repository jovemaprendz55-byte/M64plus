package com.m64plus.app

import android.net.Uri
import android.app.Activity
import android.content.pm.ActivityInfo
import android.view.View
import android.view.WindowManager
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import android.os.Handler
import android.os.Build
import android.os.PerformanceHintManager
import android.os.Looper
import android.os.SystemClock
import android.util.Log
import android.view.MotionEvent
import android.view.SurfaceHolder
import android.view.SurfaceView
import androidx.compose.foundation.background
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.geometry.Offset
import kotlin.math.roundToInt
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import java.io.File
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicLong
import java.util.concurrent.locks.LockSupport

@Composable
internal fun GameScreen(game: String, romUri: String, selectedProfile: String, onExit: () -> Unit) {
    val context = LocalContext.current
    val activity = context as? Activity
    DisposableEffect(activity) {
        val decor = activity?.window?.decorView
        val previousUiVisibility = decor?.systemUiVisibility ?: 0
        val previousFlags = activity?.window?.attributes?.flags ?: 0
        activity?.window?.addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN)
        decor?.systemUiVisibility = (
            View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY or
                View.SYSTEM_UI_FLAG_LAYOUT_STABLE or
                View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION or
                View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN or
                View.SYSTEM_UI_FLAG_HIDE_NAVIGATION or
                View.SYSTEM_UI_FLAG_FULLSCREEN
            )
        onDispose {
            decor?.systemUiVisibility = previousUiVisibility
            if ((previousFlags and WindowManager.LayoutParams.FLAG_FULLSCREEN) == 0) {
                activity?.window?.clearFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN)
            }
        }
    }
    val bridge = remember { LibretroBridge() }
    val surfaceView = remember {
        SurfaceView(context).apply {
            // Garante que a superfície nativa acompanhe toda a área da tela em landscape.
            layoutParams = android.view.ViewGroup.LayoutParams(
                android.view.ViewGroup.LayoutParams.MATCH_PARENT,
                android.view.ViewGroup.LayoutParams.MATCH_PARENT
            )
        }
    }
    val active = remember { AtomicBoolean(false) }
    val workerRunning = remember { AtomicBoolean(false) }
    val sessionId = remember { AtomicLong(0L) }
    val paused = remember { AtomicBoolean(false) }
    val glideBackend = remember { AtomicBoolean(false) }
    val glideInputRef = remember { java.util.concurrent.atomic.AtomicReference<Glide64InputAdapter?>(null) }
    var isPaused by remember { mutableStateOf(false) }
    var status by remember { mutableStateOf("Preparando renderizador Vulkan…") }
    var selectedSaveSlot by remember { mutableIntStateOf(1) }
    var showSaveControls by remember { mutableStateOf(false) }

    BackHandler {
        showSaveControls = !showSaveControls
    }

    fun requestSaveState(save: Boolean) {
        val safeGame = game.replace(Regex("[^A-Za-z0-9_-]"), "_").take(40).ifBlank { "game" }
        val stateDirectory = File(context.filesDir, "m64plus-states").apply { mkdirs() }
        val backendSuffix = when {
            glideBackend.get() || selectedProfile == "glide64" -> "glide64"
            selectedProfile == "vulkan_new" -> "vulkan_new"
            else -> "vulkan"
        }
        val stateFile = File(stateDirectory, "${safeGame}_${romUri.hashCode()}_${backendSuffix}_slot_${selectedSaveSlot}.state")
        if (!save && !stateFile.isFile) {
            status = "Slot $selectedSaveSlot ainda está vazio."
            return
        }
        if (!glideBackend.get() && paused.get()) {
            status = "Retome o jogo antes de salvar ou carregar."
            return
        }
        val accepted = if (glideBackend.get()) {
            val native = Glide64NativeProbe()
            if (save) native.nativeGlide64SaveState(stateFile.absolutePath)
            else native.nativeGlide64LoadState(stateFile.absolutePath)
        } else {
            if (save) bridge.nativeRequestSaveState(stateFile.absolutePath)
            else bridge.nativeRequestLoadState(stateFile.absolutePath)
        }
        status = when {
            !accepted -> "Não foi possível ${if (save) "salvar" else "carregar"} o slot $selectedSaveSlot."
            save -> "Salvando partida • Slot $selectedSaveSlot…"
            else -> "Carregando partida • Slot $selectedSaveSlot…"
        }
    }

    DisposableEffect(surfaceView, romUri) {
        val callback = object : SurfaceHolder.Callback {
            override fun surfaceCreated(holder: SurfaceHolder) {
                // If Android recreated the Surface while the app was in the background,
                // reconnect the existing Glide64 session instead of opening the ROM again.
                if (glideBackend.get() && workerRunning.get()) {
                    val rebound = runCatching {
                        Glide64NativeProbe().nativeGlide64SetSurface(holder.surface)
                    }.getOrDefault(false)
                    if (rebound) {
                        paused.set(false)
                        runCatching { Glide64NativeProbe().nativeGlide64SetPaused(false) }
                        Handler(Looper.getMainLooper()).post { status = "Retomando • Glide64-Accurate" }
                    } else {
                        Log.e("M64plusLifecycle", "Não foi possível reconectar a Surface Glide64.")
                    }
                    return
                }
                val session = sessionId.incrementAndGet()
                Thread({
                    // Aguarda a sessão anterior liberar o core e o frontend Vulkan.
                    while (workerRunning.get() && sessionId.get() == session) {
                        Thread.sleep(10)
                    }
                    if (sessionId.get() != session || !workerRunning.compareAndSet(false, true)) return@Thread
                    active.set(true)
                    // Prioridade de exibição sem usar prioridade máxima, para não competir
                    // desnecessariamente com o mixer de áudio do Android.
                    runCatching { android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_DISPLAY) }
                    var romFile: File? = null
                    var audioTrack: AudioTrack? = null
                    var performanceSession: PerformanceHintManager.Session? = null
                    try {
                        val directory = File(context.cacheDir, "m64plus-roms").apply { mkdirs() }
                        romFile = File(directory, "game-${System.nanoTime()}.rom")
                        val input = context.contentResolver.openInputStream(Uri.parse(romUri))
                            ?: error("Não foi possível ler o arquivo selecionado.")
                        input.use { source -> romFile!!.outputStream().use { target -> source.copyTo(target) } }

                        // O modo de teste agora mantém uma sessão Glide64 contínua na Surface do jogo.
                        val preferences = context.getSharedPreferences("m64plus", 0)
                        val useGlide64 = selectedProfile == "glide64" ||
                            (selectedProfile != "vulkan_new" && preferences.getBoolean("glide64_test_pending", false))
                        if (useGlide64) {
                            preferences.edit().putBoolean("glide64_test_pending", false).apply()
                            val glideConfig = File(context.filesDir, "glide64-config").apply { mkdirs() }
                            val glideData = File(context.filesDir, "glide64-data").apply { mkdirs() }
                            // O plugin Android usa 500 ms de buffer por padrão, o que
                            // deixa os efeitos sonoros perceptivelmente atrasados.
                            // Reduzimos o alvo para 10 ms para priorizar a menor latência possível; se houver cortes, será necessário aumentar um pouco.
                            val audioConfig = File(glideConfig, "mupen64plus.cfg")
                            val existingAudioConfig = if (audioConfig.isFile) audioConfig.readText() else ""
                            val audioSection = """[Audio-Android]
Version = 1.000000
SWAP_CHANNELS = False
HARDWARE_BUFFER_SIZE = 256
AUDIO_BUFFER_SIZE_MS = 10
VOLUME = 100
SAMPLING_RATE = 0
SAMPLING_TYPE = 0
TIME_STRETCH_ENABLED = True
FORCE_SLES = False
"""
                            val audioSectionRegex = Regex("(?ms)^\\[Audio-Android\\][^\\[]*(?=^\\[|\\z)")
                            val updatedAudioConfig = if (audioSectionRegex.containsMatchIn(existingAudioConfig)) {
                                audioSectionRegex.replace(existingAudioConfig, audioSection + "\n")
                            } else {
                                existingAudioConfig.trimEnd() + if (existingAudioConfig.isBlank()) audioSection else "\n\n" + audioSection
                            }
                            audioConfig.writeText(updatedAudioConfig)
                            val glideIni = File(glideData, "Glide64mk2.ini")
                            if (!glideIni.isFile || glideIni.length() == 0L) {
                                context.assets.open("Glide64mk2.ini").use { input ->
                                    glideIni.outputStream().use { output -> input.copyTo(output) }
                                }
                            }
                            val glide = Glide64NativeProbe()
                            // O plugin Android lê o estado "plugged" durante ROM_OPEN.
                            // Inicialize a ponte antes de abrir a ROM para que a entrada 1
                            // já esteja conectada quando o core chamar InitiateControllers.
                            Glide64InputAdapter().also { adapter ->
                                adapter.initialize()
                                glideInputRef.set(adapter)
                            }
                            glideBackend.set(true)
                            val result = glide.nativeGlide64Start(
                                holder.surface, romFile!!.absolutePath,
                                glideConfig.absolutePath, glideData.absolutePath
                            )
                            if (!result.startsWith("OK")) error(result.ifBlank { "Falha ao iniciar Glide64-Accurate." })
                            Handler(Looper.getMainLooper()).post {
                                if (sessionId.get() == session) status = "Em execução • Glide64-Accurate"
                            }
                            var lastPaused = false
                            var lastStatus = 0L
                            var glidePerfWindowStart = SystemClock.elapsedRealtime()
                            var glidePerfLastFrames = glide.nativeGlide64GetFrames()
                            while (active.get() && sessionId.get() == session) {
                                val shouldPause = paused.get()
                                if (shouldPause != lastPaused) {
                                    glide.nativeGlide64SetPaused(shouldPause)
                                    lastPaused = shouldPause
                                    // Recomeça a janela ao pausar/retomar para não contar o tempo pausado.
                                    glidePerfWindowStart = SystemClock.elapsedRealtime()
                                    glidePerfLastFrames = glide.nativeGlide64GetFrames()
                                }
                                val now = SystemClock.elapsedRealtime()
                                when (glide.nativeGlide64GetStateResult()) {
                                    1 -> Handler(Looper.getMainLooper()).post { status = "Partida carregada com sucesso." }
                                    -1 -> Handler(Looper.getMainLooper()).post { status = "Falha ao carregar a partida." }
                                    2 -> Handler(Looper.getMainLooper()).post { status = "Partida salva com sucesso." }
                                    -2 -> Handler(Looper.getMainLooper()).post { status = "Falha ao salvar a partida." }
                                }
                                if (!shouldPause && now - glidePerfWindowStart >= 5000L) {
                                    val currentFrames = glide.nativeGlide64GetFrames()
                                    val elapsed = (now - glidePerfWindowStart).coerceAtLeast(1L)
                                    val deltaFrames = (currentFrames - glidePerfLastFrames).coerceAtLeast(0)
                                    val fps = deltaFrames * 1000.0 / elapsed.toDouble()
                                    Log.i(
                                        "M64plusPerf",
                                        "PERF_GLIDE fps=%.1f frames=%d window_ms=%d".format(
                                            java.util.Locale.US, fps, deltaFrames, elapsed
                                        )
                                    )
                                    glidePerfWindowStart = now
                                    glidePerfLastFrames = currentFrames
                                }
                                if (now - lastStatus >= 1000L) {
                                    val frames = glide.nativeGlide64GetFrames()
                                    Handler(Looper.getMainLooper()).post {
                                        if (sessionId.get() == session && glideBackend.get()) {
                                            status = if (paused.get()) "Pausado • Glide64-Accurate • $frames quadros"
                                                else "Em execução • Glide64-Accurate • $frames quadros"
                                        }
                                    }
                                    lastStatus = now
                                }
                                Thread.sleep(50)
                            }
                            return@Thread
                        }

                        val corePath = File(context.applicationInfo.nativeLibraryDir,
                            "libmupen64plus_next_libretro.so").absolutePath
                        val (systemDir, saveDir) = if (selectedProfile == "vulkan_new") {
                            val profileStorage = File(context.filesDir, "vulkan-new-profile").apply { mkdirs() }
                            File(profileStorage, "n64-system").apply { mkdirs() }.absolutePath to
                                File(profileStorage, "n64-saves").apply { mkdirs() }.absolutePath
                        } else {
                            File(context.filesDir, "n64-system").apply { mkdirs() }.absolutePath to
                                File(context.filesDir, "n64-saves").apply { mkdirs() }.absolutePath
                        }
                        val nativeProfileId = if (selectedProfile == "vulkan_new") 2 else 1
                        val started = bridge.nativeStart(holder.surface, nativeProfileId, corePath, romFile!!.absolutePath, systemDir, saveDir)
                        if (!started) error(bridge.nativeGetLastError().ifBlank { "Falha desconhecida ao iniciar Vulkan." })
                        val sampleRate = bridge.nativeGetAudioSampleRate().coerceIn(22050, 96000)
                        val minBuffer = AudioTrack.getMinBufferSize(
                            sampleRate, AudioFormat.CHANNEL_OUT_STEREO, AudioFormat.ENCODING_PCM_16BIT
                        ).coerceAtLeast(8192)
                        audioTrack = runCatching {
                            AudioTrack.Builder()
                                .setAudioAttributes(AudioAttributes.Builder()
                                    .setUsage(AudioAttributes.USAGE_GAME)
                                    .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                                    .build())
                                .setAudioFormat(AudioFormat.Builder()
                                    .setSampleRate(sampleRate)
                                    .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                                    .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
                                    .build())
                                .setBufferSizeInBytes(minBuffer * 4)
                                .setTransferMode(AudioTrack.MODE_STREAM)
                                .build()
                        }.getOrNull()
                        audioTrack?.play()
                        Handler(Looper.getMainLooper()).post {
                            if (sessionId.get() == session) status = if (audioTrack != null) "Em execução • Vulkan • ParaLLEl-RDP • áudio ativo"
                                else "Em execução • Vulkan • ParaLLEl-RDP • áudio indisponível"
                        }
                        val frameRate = bridge.nativeGetFrameRate().takeIf { it in 45.0..65.0 } ?: 60.0
                        val frameDurationNs = (1_000_000_000.0 / frameRate).toLong()
                        // Informa ao Android o prazo de cada frame para o scheduler
                        // ajustar a frequência da CPU durante a emulação sustentada.
                        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                            performanceSession = runCatching {
                                context.getSystemService(PerformanceHintManager::class.java)
                                    ?.createHintSession(intArrayOf(android.os.Process.myTid()), frameDurationNs)
                            }.getOrNull()
                        }
                        var nextFrameNs = SystemClock.elapsedRealtimeNanos()
                        var pendingPcm = ShortArray(0)
                        var pendingPcmOffset = 0
                        var perfWindowStart = SystemClock.elapsedRealtime()
                        var perfFrames = 0L
                        var perfNativeNs = 0L
                        var perfNativeMaxNs = 0L
                        var perfAudioDrained = 0L
                        var perfAudioWritten = 0L
                        var perfAudioEmpty = 0L
                        var perfAudioWriteErrors = 0L
                        while (active.get() && sessionId.get() == session) {
                            if (paused.get()) {
                                nextFrameNs = SystemClock.elapsedRealtimeNanos()
                                if (audioTrack?.playState == AudioTrack.PLAYSTATE_PLAYING) {
                                    runCatching { audioTrack?.pause(); audioTrack?.flush() }
                                }
                                Thread.sleep(20)
                                continue
                            }
                            if (audioTrack != null && audioTrack?.playState != AudioTrack.PLAYSTATE_PLAYING) {
                                runCatching { audioTrack?.play() }
                            }
                            val nativeStartNs = SystemClock.elapsedRealtimeNanos()
                            bridge.nativeRunFrame()
                            when (bridge.nativeGetStateResult()) {
                                1 -> Handler(Looper.getMainLooper()).post { status = "Estado da partida concluído com sucesso." }
                                -1 -> Handler(Looper.getMainLooper()).post { status = "Falha ao salvar/carregar o estado." }
                            }
                            val nativeElapsedNs = SystemClock.elapsedRealtimeNanos() - nativeStartNs
                            runCatching { performanceSession?.reportActualWorkDuration(nativeElapsedNs) }
                            perfNativeNs += nativeElapsedNs
                            perfNativeMaxNs = maxOf(perfNativeMaxNs, nativeElapsedNs)
                            perfFrames++
                            if (audioTrack != null) {
                                if (pendingPcmOffset >= pendingPcm.size) {
                                    pendingPcm = bridge.nativeDrainAudioBuffer(8192)
                                    pendingPcmOffset = 0
                                    perfAudioDrained += pendingPcm.size
                                    if (pendingPcm.isEmpty()) perfAudioEmpty++
                                }
                                if (pendingPcmOffset < pendingPcm.size) {
                                    val written = runCatching {
                                        audioTrack.write(
                                            pendingPcm, pendingPcmOffset,
                                            pendingPcm.size - pendingPcmOffset,
                                            AudioTrack.WRITE_NON_BLOCKING
                                        )
                                    }.getOrDefault(0)
                                    if (written > 0) {
                                        pendingPcmOffset += written
                                        perfAudioWritten += written
                                    } else if (written < 0) {
                                        perfAudioWriteErrors++
                                    }
                                }
                            } else {
                                val discarded = bridge.nativeDrainAudioBuffer(8192)
                                perfAudioDrained += discarded.size
                            }
                            // Sincroniza o loop à taxa real informada pelo núcleo N64.
                            // Evita executar acima da velocidade do jogo e acumular áudio.
                            nextFrameNs += frameDurationNs
                            val frameEndNs = SystemClock.elapsedRealtimeNanos()
                            if (nextFrameNs > frameEndNs) {
                                LockSupport.parkNanos(nextFrameNs - frameEndNs)
                            } else if (frameEndNs - nextFrameNs > frameDurationNs) {
                                nextFrameNs = frameEndNs
                            }
                            val now = SystemClock.elapsedRealtime()
                            if (now - perfWindowStart >= 5000L) {
                                val seconds = (now - perfWindowStart) / 1000.0
                                Log.i("M64plusPerf", "PERF_KOTLIN target_fps=%.2f fps=%.1f native_avg_ms=%.2f native_max_ms=%.2f audio_drained_ms=%.1f audio_written_ms=%.1f empty_drains=%d write_errors=%d audio_underruns=%d".format(
                                    java.util.Locale.US,
                                    frameRate,
                                    perfFrames / seconds,
                                    if (perfFrames > 0) perfNativeNs / perfFrames / 1_000_000.0 else 0.0,
                                    perfNativeMaxNs / 1_000_000.0,
                                    perfAudioDrained / 2.0 / sampleRate * 1000.0,
                                    perfAudioWritten / 2.0 / sampleRate * 1000.0,
                                    perfAudioEmpty,
                                    perfAudioWriteErrors,
                                    audioTrack?.underrunCount ?: -1
                                ))
                                perfWindowStart = now
                                perfFrames = 0L
                                perfNativeNs = 0L
                                perfNativeMaxNs = 0L
                                perfAudioDrained = 0L
                                perfAudioWritten = 0L
                                perfAudioEmpty = 0L
                                perfAudioWriteErrors = 0L
                            }
                        }
                    } catch (error: Throwable) {
                        Handler(Looper.getMainLooper()).post {
                            if (sessionId.get() == session) status = error.message ?: "Falha ao iniciar o jogo."
                        }
                    } finally {
                        runCatching { performanceSession?.close() }
                        performanceSession = null
                        runCatching { audioTrack?.stop() }
                        runCatching { audioTrack?.release() }
                        // nativeStart pode falhar após reservar Surface/Vulkan; stop também limpa inicializações parciais.
                        if (glideBackend.get()) {
                            runCatching { glideInputRef.getAndSet(null)?.releaseAll() }
                            runCatching { Glide64NativeProbe().nativeGlide64Stop() }
                            glideBackend.set(false)
                        } else {
                            runCatching { bridge.nativeStop() }
                        }
                        romFile?.delete()
                        active.set(false)
                        workerRunning.set(false)
                    }
                }, "M64plus-Emulation").apply { priority = Thread.NORM_PRIORITY }.start()
            }

            override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) = Unit
            override fun surfaceDestroyed(holder: SurfaceHolder) {
                if (glideBackend.get() && workerRunning.get()) {
                    // Keep the ROM/core alive while Android temporarily removes the window.
                    paused.set(true)
                    runCatching { Glide64NativeProbe().nativeGlide64SetPaused(true) }
                    Handler(Looper.getMainLooper()).post { status = "Em pausa • aguardando tela" }
                    return
                }
                // Invalida também threads que ainda estejam aguardando a sessão anterior.
                sessionId.incrementAndGet()
                active.set(false)
            }
        }
        surfaceView.holder.addCallback(callback)
        onDispose {
            surfaceView.holder.removeCallback(callback)
            // Impede que uma thread atrasada inicie o core após a tela sair da composição.
            sessionId.incrementAndGet()
            active.set(false)
            paused.set(false)
        }
    }

    BoxWithConstraints(Modifier.fillMaxSize().background(Color.Black)) {
        val screenW = maxWidth
        val screenH = maxHeight

        AndroidView(
            factory = { surfaceView },
            modifier = Modifier.fillMaxSize().background(Color.Black)
        )

        // Menu de estados aparece somente quando o usuário aperta Voltar.
        if (showSaveControls) {
            Row(
                modifier = Modifier.align(Alignment.TopCenter).padding(top = 8.dp)
                    .clip(RoundedCornerShape(18.dp)).background(Color(0xE6241018))
                    .padding(horizontal = 6.dp, vertical = 4.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(4.dp)
            ) {
                TextButton(onClick = {
                    selectedSaveSlot = if (selectedSaveSlot >= 3) 1 else selectedSaveSlot + 1
                }) {
                    Text("SLOT $selectedSaveSlot", color = Color.White, fontSize = 11.sp, fontWeight = FontWeight.Bold)
                }
                TextButton(onClick = { requestSaveState(true) }) {
                    Text("SALVAR", color = Color(0xFFFFD7E1), fontSize = 11.sp, fontWeight = FontWeight.Bold)
                }
                TextButton(onClick = { requestSaveState(false) }) {
                    Text("CARREGAR", color = Color.White, fontSize = 11.sp, fontWeight = FontWeight.Bold)
                }
                TextButton(onClick = { showSaveControls = false }) {
                    Text("FECHAR", color = Color.White, fontSize = 11.sp, fontWeight = FontWeight.Bold)
                }
            }
        }

        // O botão SAIR permanece disponível mesmo com o menu fechado.
        Button(
            onClick = onExit,
            modifier = Modifier.align(Alignment.TopCenter).padding(top = if (showSaveControls) 54.dp else 6.dp).height(32.dp),
            contentPadding = PaddingValues(horizontal = 14.dp, vertical = 0.dp),
            shape = RoundedCornerShape(16.dp),
            colors = ButtonDefaults.buttonColors(containerColor = Color(0xFF702638))
        ) {
            Text("SAIR", color = Color.White, fontSize = 10.sp, fontWeight = FontWeight.Bold)
        }

        // Posições proporcionais à tela: mantém a composição da referência 20:9
        // mesmo quando a resolução ou a densidade do aparelho muda.
        Box(Modifier.align(Alignment.TopStart).offset(
            x = screenW * 0.098f - 38.dp, y = screenH * 0.148f - 38.dp
        )) {
            PadButton("R", bridge, 52) { pressed -> if (glideBackend.get()) glideInputRef.get()?.setButton(12, pressed) else bridge.nativeSetButton(2, pressed) }
        }
        Box(Modifier.align(Alignment.TopStart).offset(
            x = screenW * 0.210f - 38.dp, y = screenH * 0.148f - 38.dp
        )) {
            PadButton("L", bridge, 52) { pressed -> if (glideBackend.get()) glideInputRef.get()?.setButton(13, pressed) else bridge.nativeSetButton(12, pressed) }
        }
        Box(Modifier.align(Alignment.TopStart).offset(
            x = screenW * 0.902f - 37.dp, y = screenH * 0.148f - 37.dp
        )) {
            PadButton("Z", bridge, 50) { pressed -> if (glideBackend.get()) glideInputRef.get()?.setButton(5, pressed) else bridge.nativeSetButton(12, pressed) }
        }

        Box(Modifier.align(Alignment.TopStart).offset(
            x = screenW * 0.105f - 75.dp, y = screenH * 0.784f - 75.dp
        )) {
            VirtualStick(bridge, sizeDp = 150) { x, y ->
                if (glideBackend.get()) {
                    glideInputRef.get()?.setAnalog(x, y)
                    true
                } else false
            }
        }

        // Los cuatro C forman un rombo compacto, por encima de A/B.
        Box(Modifier.align(Alignment.TopStart).offset(
            x = screenW * 0.790f - 33.dp, y = screenH * 0.292f - 33.dp
        )) {
            PadButton("C↑", bridge, 42) { pressed -> if (glideBackend.get()) glideInputRef.get()?.setButton(11, pressed) else bridge.nativeSetButton(9, pressed) }
        }
        Box(Modifier.align(Alignment.TopStart).offset(
            x = screenW * 0.750f - 33.dp, y = screenH * 0.420f - 33.dp
        )) {
            PadButton("C←", bridge, 42) { pressed -> if (glideBackend.get()) glideInputRef.get()?.setButton(9, pressed) else bridge.nativeSetButton(10, pressed) }
        }
        Box(Modifier.align(Alignment.TopStart).offset(
            x = screenW * 0.830f - 33.dp, y = screenH * 0.420f - 33.dp
        )) {
            PadButton("C→", bridge, 42) { pressed -> if (glideBackend.get()) glideInputRef.get()?.setButton(8, pressed) else bridge.nativeSetButton(11, pressed) }
        }
        Box(Modifier.align(Alignment.TopStart).offset(
            x = screenW * 0.790f - 33.dp, y = screenH * 0.545f - 33.dp
        )) {
            PadButton("C↓", bridge, 42) { pressed -> if (glideBackend.get()) glideInputRef.get()?.setButton(10, pressed) else bridge.nativeSetButton(8, pressed) }
        }

        // A/B na mesma linha, no canto inferior direito, com espaço visível.
        Box(Modifier.align(Alignment.TopStart).offset(
            x = screenW * 0.850f - 46.dp, y = screenH * 0.736f - 46.dp
        )) {
            PadButton("B", bridge, 64, 28) { pressed -> if (glideBackend.get()) glideInputRef.get()?.setButton(6, pressed) else bridge.nativeSetButton(1, pressed) }
        }
        Box(Modifier.align(Alignment.TopStart).offset(
            x = screenW * 0.935f - 46.dp, y = screenH * 0.736f - 46.dp
        )) {
            PadButton("A", bridge, 64, 28) { pressed -> if (glideBackend.get()) glideInputRef.get()?.setButton(7, pressed) else bridge.nativeSetButton(0, pressed) }
        }

        Box(Modifier.align(Alignment.TopStart).offset(
            x = screenW * 0.497f - 45.dp, y = screenH * 0.887f - 45.dp
        )) {
            PadButton("START", bridge, 66) { pressed -> if (glideBackend.get()) glideInputRef.get()?.setButton(4, pressed) else bridge.nativeSetButton(3, pressed) }
        }

        // Pausa por toque longo no canto superior direito, sem botão visível.
        Box(
            Modifier.align(Alignment.TopEnd).size(42.dp)
                .pointerInput(Unit) {
                    detectTapGestures(onLongPress = {
                        isPaused = !isPaused
                        paused.set(isPaused)
                        status = if (isPaused) "Pausado" else "Em execução"
                    })
                }
        )
    }
}

@Composable
private fun PadButton(label: String, bridge: LibretroBridge, diameter: Int = 42, touchExtra: Int = 24, onGlideButton: (Boolean) -> Unit) {
    Box(
        Modifier.size((diameter + touchExtra).dp)
            .pointerInput(label, diameter, touchExtra) {
                awaitEachGesture {
                    val down = awaitFirstDown(requireUnconsumed = false, pass = PointerEventPass.Initial)
                    down.consume()
                    onGlideButton(true)
                    try {
                        var pressed = true
                        while (pressed) {
                            val event = awaitPointerEvent(PointerEventPass.Initial)
                            val change = event.changes.firstOrNull { it.id == down.id }
                            if (change == null) continue
                            change.consume()
                            pressed = change.pressed
                        }
                    } finally {
                        onGlideButton(false)
                    }
                }
            },
        contentAlignment = Alignment.Center
    ) {
        Box(
            Modifier.size(diameter.dp).clip(CircleShape).background(Color(0xFF702638)),
            contentAlignment = Alignment.Center
        ) {
            Text(label, color = Color.White, fontSize = if (label.length > 2) 8.sp else 14.sp, fontWeight = FontWeight.Bold)
        }
    }
}


@Composable
private fun VirtualStick(bridge: LibretroBridge, sizeDp: Int = 116, onGlideAnalog: (Float, Float) -> Boolean) {
    var stickX by remember { mutableFloatStateOf(0f) }
    var stickY by remember { mutableFloatStateOf(0f) }
    val diameterPx = with(androidx.compose.ui.platform.LocalDensity.current) { sizeDp.dp.toPx() }
    Box(
        Modifier.size(sizeDp.dp).clip(CircleShape)
            .background(Color(0xFF35151E))
            .pointerInput(Unit) {
                awaitEachGesture {
                    val down = awaitFirstDown(requireUnconsumed = false, pass = PointerEventPass.Initial)
                    val pointerId = down.id
                    val radius = diameterPx / 2f
                    fun updateStick(position: androidx.compose.ui.geometry.Offset) {
                        val dx = (position.x - radius) / (radius * 0.72f)
                        val dy = (position.y - radius) / (radius * 0.72f)
                        val magnitude = kotlin.math.sqrt(dx * dx + dy * dy)
                        val scale = if (magnitude > 1f) 1f / magnitude else 1f
                        val x = (dx * scale).coerceIn(-1f, 1f)
                        val y = (dy * scale).coerceIn(-1f, 1f)
                        stickX = x
                        stickY = y
                        if (!onGlideAnalog(x, y)) {
                            bridge.nativeSetAnalog(0, (x * 32767f).roundToInt())
                            bridge.nativeSetAnalog(1, (y * 32767f).roundToInt())
                        }
                    }
                    fun releaseStick() {
                        stickX = 0f
                        stickY = 0f
                        if (!onGlideAnalog(0f, 0f)) {
                            bridge.nativeSetAnalog(0, 0)
                            bridge.nativeSetAnalog(1, 0)
                        }
                    }
                    updateStick(down.position)
                    try {
                        var pressed = true
                        while (pressed) {
                            val event = awaitPointerEvent(PointerEventPass.Initial)
                            val change = event.changes.firstOrNull { it.id == pointerId }
                            if (change?.pressed == true) updateStick(change.position)
                            else pressed = false
                        }
                    } finally {
                        releaseStick()
                    }
                }
            },
        contentAlignment = Alignment.Center
    ) {
        Box(Modifier.size((sizeDp * 0.71f).dp).clip(CircleShape).background(Color(0xFF263653)))
        Box(
            Modifier.offset(x = (stickX * sizeDp * 0.22f).dp, y = (stickY * sizeDp * 0.22f).dp)
                .size((sizeDp * 0.36f).dp).clip(CircleShape).background(Color(0xFFD97886)),
            contentAlignment = Alignment.Center
        ) {
            Box(Modifier.size((sizeDp * 0.10f).dp).clip(CircleShape).background(Color(0xFF263653)))
        }
    }
}
