package me.weishu.kernelsu.webui

import java.io.File
import java.io.FileOutputStream
import java.io.InputStream
import java.io.OutputStream

const val DEFAULT_WEBUI_DOWNLOAD_NAME = "download.bin"

fun resolveWebUIDownloadFile(downloadsDir: File, requestedFileName: String?): File {
    val fileName = sanitizeWebUIDownloadFileName(requestedFileName)
    return File(downloadsDir, fileName)
}

fun sanitizeWebUIDownloadFileName(requestedFileName: String?): String {
    val trimmed = requestedFileName?.trim().orEmpty()
    if (trimmed.isEmpty()) return DEFAULT_WEBUI_DOWNLOAD_NAME

    val candidate = trimmed
        .substringAfterLast('/')
        .substringAfterLast('\\')
        .trim()

    if (candidate.isEmpty() || candidate == "." || candidate == "..") {
        return DEFAULT_WEBUI_DOWNLOAD_NAME
    }

    return candidate
}

fun resolveWebUIDownloadMimeType(fileName: String, providedMimeType: String? = null): String =
    providedMimeType?.trim()?.takeIf { it.isNotEmpty() }
        ?: MimeUtil.getMimeFromFileName(fileName)
        ?: "application/octet-stream"

fun writeWebUIDownload(
    target: File,
    source: InputStream,
    outputStreamFactory: (File) -> OutputStream = ::FileOutputStream,
    onBytesWritten: (Long) -> Unit = {},
): Long {
    target.parentFile?.mkdirs()
    return outputStreamFactory(target).use { output ->
        writeWebUIDownload(source, output, onBytesWritten)
    }
}

fun writeWebUIDownload(
    source: InputStream,
    output: OutputStream,
    onBytesWritten: (Long) -> Unit = {},
): Long {
    output.buffered(64 * 1024).use { bufferedOutput ->
        val buffer = ByteArray(8 * 1024)
        var total = 0L
        while (true) {
            val read = source.read(buffer)
            if (read == -1) {
                break
            }
            bufferedOutput.write(buffer, 0, read)
            total += read
            onBytesWritten(total)
        }
        bufferedOutput.flush()
        return total
    }
}
