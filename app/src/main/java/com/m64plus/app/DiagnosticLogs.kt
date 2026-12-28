package com.m64plus.app

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.widget.Toast
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * Coleta os buffers disponíveis do logcat, incluindo o buffer crash.
 * Em versões recentes do Android, o sistema pode restringir parte dos tombstones.
 */
internal object DiagnosticLogs {
    private const val MAX_CHARS = 1_000_000

    fun copyRecentLogs(context: Context) {
        val report = runCatching {
            val process = Runtime.getRuntime().exec(
                arrayOf("logcat", "-b", "all", "-d", "-v", "threadtime", "-t", "6000")
            )
            val output = process.inputStream.bufferedReader().use { it.readText() }
            val errors = process.errorStream.bufferedReader().use { it.readText() }
            process.waitFor()
            buildReport(context, output, errors)
        }.getOrElse { error ->
            "M64plus - RELATÓRIO DE DIAGNÓSTICO\nFalha ao executar logcat: ${error.javaClass.simpleName}: ${error.message}"
        }

        val clipboard = context.getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
        clipboard.setPrimaryClip(ClipData.newPlainText("M64plus logs", report))
        Toast.makeText(context, "Logs copiados. Cole aqui na conversa.", Toast.LENGTH_LONG).show()
    }

    private fun buildReport(context: Context, raw: String, errors: String): String {
        val device = "${android.os.Build.MANUFACTURER} ${android.os.Build.MODEL} / Android ${android.os.Build.VERSION.RELEASE} (SDK ${android.os.Build.VERSION.SDK_INT})"
        val timestamp = SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.US).format(Date())
        val report = buildString {
            appendLine("M64plus - RELATÓRIO DE DIAGNÓSTICO")
            appendLine("Coletado: $timestamp")
            appendLine("Dispositivo: $device")
            appendLine("Pacote: ${context.packageName}")
            appendLine("--- LOGCAT COMPLETO (buffers disponíveis, últimas 6000 linhas) ---")
            append(raw)
            if (errors.isNotBlank()) {
                appendLine()
                appendLine("--- AVISOS DO LOGCAT ---")
                append(errors)
            }
        }
        return if (report.length <= MAX_CHARS) report else {
            "AVISO: relatório limitado aos dados mais recentes.\n" + report.takeLast(MAX_CHARS - 60)
        }
    }
}
