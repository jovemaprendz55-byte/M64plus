package com.m64plus.app

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.widget.Toast
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * Coleta o buffer recente do logcat depois que o processo do jogo encerra.
 * O Android mantém registros nativos do processo que caiu no buffer do sistema.
 */
internal object DiagnosticLogs {
    private const val MAX_CHARS = 700_000

    fun copyRecentLogs(context: Context) {
        val report = runCatching {
            val process = Runtime.getRuntime().exec(
                arrayOf("logcat", "-d", "-v", "threadtime", "-t", "4000")
            )
            val output = process.inputStream.bufferedReader().use { it.readText() }
            process.errorStream.bufferedReader().use { it.readText() }
            process.waitFor()
            buildReport(context, output)
        }.getOrElse { error ->
            "M64plus diagnostic log\nFalha ao executar logcat: ${error.javaClass.simpleName}: ${error.message}"
        }

        val clipboard = context.getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
        clipboard.setPrimaryClip(ClipData.newPlainText("M64plus logs", report))
        Toast.makeText(context, "Logs copiados. Cole aqui na conversa.", Toast.LENGTH_LONG).show()
    }

    private fun buildReport(context: Context, raw: String): String {
        val keywords = listOf(
            "M64plus", "m64plus", "mupen64plus", "ParaLLEl", "Vulkan",
            "Fatal signal", "signal ", "AndroidRuntime", "DEBUG", "libc",
            "backtrace", "tombstone", "BuildId", "Abort message",
            "#00", "#01", "#02", "#03", "#04", "#05", "#06", "#07",
            "#08", "#09", "#10", "#11", "#12", "#13", "#14", "#15"
        )
        val lines = raw.lineSequence().toList()
        val selected = lines.filter { line ->
            keywords.any { key -> line.contains(key, ignoreCase = true) }
        }
        val useful = (if (selected.isNotEmpty()) selected else lines.takeLast(250))
            .takeLast(1800).joinToString("\n")
        val device = "${android.os.Build.MANUFACTURER} ${android.os.Build.MODEL} / Android ${android.os.Build.VERSION.RELEASE} (SDK ${android.os.Build.VERSION.SDK_INT})"
        val timestamp = SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.US).format(Date())
        val report = buildString {
            appendLine("M64plus - RELATÓRIO DE DIAGNÓSTICO")
            appendLine("Coletado: $timestamp")
            appendLine("Dispositivo: $device")
            appendLine("Pacote: ${context.packageName}")
            appendLine("--- LOGCAT (eventos filtrados) ---")
            append(useful)
        }
        return if (report.length <= MAX_CHARS) report else report.takeLast(MAX_CHARS)
    }
}
