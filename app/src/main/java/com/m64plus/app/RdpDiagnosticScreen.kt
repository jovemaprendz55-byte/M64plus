package com.m64plus.app

import android.graphics.Bitmap
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

@Composable
internal fun RdpDiagnosticScreen(onBack: () -> Unit) {
    val width = 128
    val height = 80
    var refreshKey by remember { mutableIntStateOf(0) }
    var pixels by remember { mutableStateOf<IntArray?>(null) }
    var error by remember { mutableStateOf<String?>(null) }

    LaunchedEffect(refreshKey) {
        pixels = null
        error = null
        val result = withContext(Dispatchers.Default) {
            runCatching { RdpDiagnosticBridge.nativeRenderFillCycleTest(width, height) }
        }
        result.onSuccess {
            if (it.size == width * height) pixels = it
            else error = "O renderizador não devolveu um framebuffer válido."
        }.onFailure {
            error = it.message ?: "Falha ao executar o teste nativo."
        }
    }

    val bitmap = remember(pixels) {
        pixels?.let { Bitmap.createBitmap(it, width, height, Bitmap.Config.ARGB_8888) }
    }

    Column(
        Modifier.fillMaxSize().background(Color(0xFF090D18)).padding(22.dp),
        horizontalAlignment = Alignment.CenterHorizontally
    ) {
        Text("M64plus", color = Color(0xFF4F8CFF), fontSize = 11.sp,
            fontWeight = FontWeight.Bold, letterSpacing = 2.sp)
        Spacer(Modifier.height(8.dp))
        Text("Teste do RDP autoral", color = Color.White,
            fontSize = 25.sp, fontWeight = FontWeight.ExtraBold)
        Spacer(Modifier.height(8.dp))
        Text(
            "Cena sintética gerada no celular pelo caminho de framebuffer e retângulos do ciclo fill.",
            color = Color(0xFF9AA8C2), fontSize = 12.sp, lineHeight = 18.sp
        )
        Spacer(Modifier.height(22.dp))

        if (bitmap != null) {
            Image(
                bitmap = bitmap.asImageBitmap(),
                contentDescription = "Imagem produzida pelo teste do renderizador RDP",
                modifier = Modifier.fillMaxWidth().aspectRatio(width.toFloat() / height)
                    .clip(RoundedCornerShape(14.dp)),
                contentScale = ContentScale.FillBounds
            )
            Spacer(Modifier.height(12.dp))
            Text("FRAMEBUFFER 128 × 80 • RGBA32",
                color = Color(0xFF83D6A5), fontSize = 11.sp, fontWeight = FontWeight.Bold)
        } else if (error != null) {
            Text(error!!, color = Color(0xFFFF8B8B), fontSize = 13.sp)
        } else {
            CircularProgressIndicator(color = Color(0xFF4F8CFF))
            Spacer(Modifier.height(8.dp))
            Text("Executando teste nativo…", color = Color(0xFF9AA8C2), fontSize = 12.sp)
        }

        Spacer(Modifier.height(18.dp))
        Text(
            "Este teste confirma somente a escrita e leitura do framebuffer e o preenchimento de retângulos. Triângulos 3D, texturas, combiner e blender ainda não estão prontos; por isso o teste não usa uma ROM.",
            color = Color(0xFF9AA8C2), fontSize = 11.sp, lineHeight = 17.sp
        )
        Spacer(Modifier.weight(1f))
        OutlinedButton(
            onClick = { refreshKey++ },
            modifier = Modifier.fillMaxWidth(),
            colors = ButtonDefaults.outlinedButtonColors(contentColor = Color.White)
        ) { Text("REPETIR TESTE") }
        Spacer(Modifier.height(8.dp))
        Button(
            onClick = onBack, modifier = Modifier.fillMaxWidth(),
            colors = ButtonDefaults.buttonColors(containerColor = Color(0xFF4F8CFF))
        ) { Text("VOLTAR", fontWeight = FontWeight.Bold) }
    }
}
