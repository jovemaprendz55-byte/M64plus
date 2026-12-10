package com.m64plus.app

import android.net.Uri
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import android.os.Handler
import android.os.Looper
import android.view.SurfaceHolder
import android.view.SurfaceView
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import java.io.File
import java.util.concurrent.atomic.AtomicBoolean

@Composable
internal fun GameScreen(game: String, romUri: String, onExit: () -> Unit) {
    val context = LocalContext.current
    val bridge = remember { LibretroBridge() }
    val surfaceView = remember { SurfaceView(context) }
    val active = remember { AtomicBoolean(false) }
    var status by remember { mutableStateOf("Preparando renderizador Vulkan…") }

    DisposableEffect(surfaceView, romUri) {
        val callback = object : SurfaceHolder.Callback {
            override fun surfaceCreated(holder: SurfaceHolder) {
                if (!active.compareAndSet(false, true)) return
                Thread({
                    var romFile: File? = null
                    var audioTrack: AudioTrack? = null
                    try {
                        val directory = File(context.cacheDir, "m64plus-roms").apply { mkdirs() }
                        romFile = File(directory, "game-${System.nanoTime()}.rom")
                        val input = context.contentResolver.openInputStream(Uri.parse(romUri))
                            ?: error("Não foi possível ler o arquivo selecionado.")
                        input.use { source -> romFile!!.outputStream().use { target -> source.copyTo(target) } }

                        val corePath = File(context.applicationInfo.nativeLibraryDir,
                            "libmupen64plus_next_libretro.so").absolutePath
                        val systemDir = File(context.filesDir, "n64-system").apply { mkdirs() }.absolutePath
                        val saveDir = File(context.filesDir, "n64-saves").apply { mkdirs() }.absolutePath
                        val started = bridge.nativeStart(holder.surface, corePath, romFile!!.absolutePath, systemDir, saveDir)
                        if (!started) error("Não foi possível iniciar o núcleo Vulkan. Verifique a compatibilidade do aparelho.")
                        val minBuffer = AudioTrack.getMinBufferSize(
                            44100, AudioFormat.CHANNEL_OUT_STEREO, AudioFormat.ENCODING_PCM_16BIT
                        ).coerceAtLeast(8192)
                        audioTrack = runCatching {
                            AudioTrack.Builder()
                                .setAudioAttributes(AudioAttributes.Builder()
                                    .setUsage(AudioAttributes.USAGE_GAME)
                                    .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                                    .build())
                                .setAudioFormat(AudioFormat.Builder()
                                    .setSampleRate(44100)
                                    .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                                    .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
                                    .build())
                                .setBufferSizeInBytes(minBuffer * 4)
                                .setTransferMode(AudioTrack.MODE_STREAM)
                                .build()
                        }.getOrNull()
                        audioTrack?.play()
                        Handler(Looper.getMainLooper()).post {
                            status = if (audioTrack != null) "Em execução • ParaLLEl-RDP • áudio ativo"
                                else "Em execução • ParaLLEl-RDP • áudio indisponível"
                        }
                        while (active.get()) {
                            bridge.nativeRunFrame()
                            val pcm = bridge.nativeDrainAudioBuffer(8192)
                            if (pcm.isNotEmpty()) runCatching { audioTrack?.write(pcm, 0, pcm.size, AudioTrack.WRITE_NON_BLOCKING) }
                            Thread.sleep(1)
                        }
                    } catch (error: Throwable) {
                        Handler(Looper.getMainLooper()).post {
                            status = error.message ?: "Falha ao iniciar o jogo."
                        }
                    } finally {
                        runCatching { audioTrack?.stop() }
                        runCatching { audioTrack?.release() }
                        runCatching { bridge.nativeStop() }
                        romFile?.delete()
                        active.set(false)
                    }
                }, "M64plus-Emulation").apply { priority = Thread.MAX_PRIORITY }.start()
            }

            override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) = Unit
            override fun surfaceDestroyed(holder: SurfaceHolder) {
                active.set(false)
            }
        }
        surfaceView.holder.addCallback(callback)
        onDispose {
            surfaceView.holder.removeCallback(callback)
            active.set(false)
        }
    }

    Column(Modifier.fillMaxSize().background(Color(0xFF090D18))) {
        Row(
            Modifier.fillMaxWidth().background(Color(0xFF131B2D)).padding(horizontal = 16.dp, vertical = 12.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            TextButton(onClick = onExit, contentPadding = PaddingValues(0.dp)) {
                Text("SAIR", color = Color(0xFF8FB2FF), fontWeight = FontWeight.Bold)
            }
            Spacer(Modifier.width(12.dp))
            Column(Modifier.weight(1f)) {
                Text(game, color = Color.White, fontSize = 14.sp, fontWeight = FontWeight.Bold, maxLines = 1)
                Text(status, color = Color(0xFF9AA8C2), fontSize = 9.sp, maxLines = 2)
            }
            Text("N64", color = Color(0xFF8FB2FF), fontWeight = FontWeight.ExtraBold)
        }
        AndroidView(factory = { surfaceView }, modifier = Modifier.fillMaxWidth().weight(1f).background(Color.Black))
        Row(
            Modifier.fillMaxWidth().background(Color(0xFF0E1525)).padding(horizontal = 18.dp, vertical = 12.dp),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(5.dp)) {
                Row(horizontalArrangement = Arrangement.spacedBy(5.dp)) {
                    Spacer(Modifier.size(42.dp))
                    PadButton("▲", 4, bridge)
                    Spacer(Modifier.size(42.dp))
                }
                Row(horizontalArrangement = Arrangement.spacedBy(5.dp)) {
                    PadButton("◀", 6, bridge)
                    Spacer(Modifier.size(42.dp))
                    PadButton("▶", 7, bridge)
                }
                Row(horizontalArrangement = Arrangement.spacedBy(5.dp)) {
                    Spacer(Modifier.size(42.dp))
                    PadButton("▼", 5, bridge)
                    Spacer(Modifier.size(42.dp))
                }
            }
            Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(2.dp)) {
                    PadButton("C↑", 9, bridge, 28)
                    Row(horizontalArrangement = Arrangement.spacedBy(2.dp)) {
                        PadButton("C←", 10, bridge, 28)
                        Spacer(Modifier.size(28.dp))
                        PadButton("C→", 11, bridge, 28)
                    }
                    PadButton("C↓", 8, bridge, 28)
                }
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalAlignment = Alignment.CenterVertically) {
                    PadButton("B", 1, bridge, 42)
                    PadButton("A", 0, bridge, 48)
                }
                Row(horizontalArrangement = Arrangement.spacedBy(5.dp), verticalAlignment = Alignment.CenterVertically) {
                    PadButton("L", 2, bridge, 34)
                    PadButton("Z", 12, bridge, 38)
                    PadButton("R", 13, bridge, 34)
                    PadButton("START", 3, bridge, 48)
                }
            }
        }
    }
}

@Composable
private fun PadButton(label: String, buttonId: Int, bridge: LibretroBridge, diameter: Int = 42) {
    Box(
        Modifier.size(diameter.dp).clip(CircleShape)
            .background(Color(0xFF263653))
            .pointerInput(buttonId) {
                detectTapGestures(onPress = {
                    bridge.nativeSetButton(buttonId, true)
                    try { tryAwaitRelease() } finally { bridge.nativeSetButton(buttonId, false) }
                })
            },
        contentAlignment = Alignment.Center
    ) {
        Text(label, color = Color.White, fontSize = if (label.length > 2) 8.sp else 14.sp, fontWeight = FontWeight.Bold)
    }
}
