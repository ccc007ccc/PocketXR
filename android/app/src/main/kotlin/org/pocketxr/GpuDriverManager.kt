package org.pocketxr

import android.content.Context
import android.net.Uri
import android.os.Build
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import java.io.InputStream
import java.nio.charset.StandardCharsets
import java.security.MessageDigest
import java.util.zip.ZipInputStream

internal data class GpuDriver(
    val id: String,
    val name: String,
    val version: String,
    val api: String,
    val icd: File
)

internal object GpuDriverManager {
    private const val PREFS = "gpu_drivers"
    private const val SELECTED = "selected"
    private const val ROOT = "vulkan-drivers"
    private const val MAX_ENTRY = 32L * 1024 * 1024
    private const val MAX_TOTAL = 64L * 1024 * 1024

    fun selectedIcd(context: Context): String {
        val id = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getString(SELECTED, "").orEmpty()
        return list(context).firstOrNull { it.id == id }?.icd?.absolutePath.orEmpty()
    }

    fun select(context: Context, id: String?) {
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putString(SELECTED, id.orEmpty()).apply()
    }

    fun list(context: Context): List<GpuDriver> {
        val root = File(context.filesDir, ROOT)
        return root.listFiles()?.mapNotNull { directory ->
            runCatching {
                val meta = JSONObject(File(directory, "meta.json").readText())
                val icd = File(directory, "icd.json")
                require(icd.isFile && File(directory, "libvulkan_freedreno.so").isFile)
                    val version = meta.optString("driverVersion", "unknown")
                    val api = meta.optString("apiVersion", "").ifEmpty { version.removePrefix("Vulkan ") }
                    GpuDriver(directory.name, meta.optString("name", directory.name), version, api, icd)
            }.getOrNull()
        }?.sortedBy { it.name.lowercase() } ?: emptyList()
    }

    fun import(context: Context, uri: Uri): GpuDriver {
        val entries = linkedMapOf<String, ByteArray>()
        var total = 0L
        context.contentResolver.openInputStream(uri).use { input ->
            requireNotNull(input) { "Cannot open driver archive" }
            ZipInputStream(input).use { zip ->
                while (true) {
                    val entry = zip.nextEntry ?: break
                    require(!entry.isDirectory && !entry.name.contains("..") && !entry.name.startsWith("/")) { "Invalid archive path" }
                    require(entry.name == "meta.json" || entry.name == "libvulkan_freedreno.so") { "Archive must contain meta.json and libvulkan_freedreno.so" }
                    val bytes = readLimited(zip, MAX_ENTRY)
                    total += bytes.size
                    require(total <= MAX_TOTAL) { "Driver archive is too large" }
                    entries[entry.name] = bytes
                    zip.closeEntry()
                }
            }
        }
        val metaBytes = requireNotNull(entries["meta.json"]) { "Missing meta.json" }
        val library = requireNotNull(entries["libvulkan_freedreno.so"]) { "Missing libvulkan_freedreno.so" }
        require(library.size > 64 && library[0] == 0x7f.toByte() && library[1] == 'E'.code.toByte() &&
            library[2] == 'L'.code.toByte() && library[3] == 'F'.code.toByte() && library[4] == 2.toByte()) { "Driver is not a 64-bit ELF" }
        require((library[18].toInt() and 0xff) == 0xb7 && (library[19].toInt() and 0xff) == 0x00) { "Driver is not ARM64" }
        val meta = JSONObject(String(metaBytes, StandardCharsets.UTF_8))
        require(meta.optInt("schemaVersion", 0) == 1) { "Unsupported driver metadata" }
        require(meta.optString("libraryName") == "libvulkan_freedreno.so") { "Unexpected Vulkan library" }
        require(meta.optInt("minApi", 28) <= Build.VERSION.SDK_INT) { "Driver requires a newer Android version" }
        val version = meta.optString("driverVersion", "unknown")
        val api = meta.optString("apiVersion", "").ifEmpty { version.removePrefix("Vulkan ") }
            .takeIf { it.matches(Regex("\\d+\\.\\d+\\.\\d+")) } ?: "1.3.0"
        val digest = MessageDigest.getInstance("SHA-256").digest(library).joinToString("") { "%02x".format(it) }.take(16)
        val id = "turnip-$digest"
        val directory = File(File(context.filesDir, ROOT), id)
        require(directory.mkdirs() || directory.isDirectory) { "Cannot create driver directory" }
        File(directory, "libvulkan_freedreno.so").writeBytes(library)
        File(directory, "meta.json").writeBytes(metaBytes)
        val escaped = JSONObject.quote(File(directory, "libvulkan_freedreno.so").absolutePath)
        File(directory, "icd.json").writeText("{\"file_format_version\":\"1.0.0\",\"ICD\":{\"library_path\":$escaped,\"api_version\":${JSONObject.quote(api)}}}")
        select(context, id)
        return list(context).first { it.id == id }
    }

    private fun readLimited(input: InputStream, limit: Long): ByteArray {
        val output = java.io.ByteArrayOutputStream()
        val buffer = ByteArray(8192)
        while (true) {
            val count = input.read(buffer)
            if (count < 0) break
            require(output.size() + count <= limit) { "Driver entry is too large" }
            output.write(buffer, 0, count)
        }
        return output.toByteArray()
    }
}
