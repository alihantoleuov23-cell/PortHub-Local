package dev.porthub.epic

import dev.porthub.gog.GogClient
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import java.io.IOException
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.security.MessageDigest
import java.util.Base64

/** A chunk in Epic's content store; [guid] is the four little-endian u32 words. */
data class EpicChunk(
    val guid: IntArray,
    val hash: Long,
    val groupNum: Int,
    val windowSize: Int,
    val fileSize: Long,
    val secretGuid: IntArray? = null,
) {
    val key: String get() = guid.joinToString("") { "%08X".format(it) }

    /** Path below the CDN base URL (Legendary's ChunkInfo.path). */
    fun path(featureLevel: Int): String {
        val dir = when {
            featureLevel >= 22 -> "ChunksV5"
            featureLevel >= 15 -> "ChunksV4"
            featureLevel >= 6 -> "ChunksV3"
            featureLevel >= 3 -> "ChunksV2"
            else -> "Chunks"
        }
        if (featureLevel < 22) {
            return "%s/%02d/%016X_%s.chunk".format(dir, groupNum, hash, key)
        }
        val b64 = Base64.getUrlEncoder().withoutPadding()
        val secret = secretGuid?.takeIf { s -> s.any { it != 0 } }
            ?.let { b64.encodeToString(le32(it)) } ?: "plain"
        val hashB = ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN).putLong(hash).array()
        return "%s/%s/%02d/%s_%s.chunk".format(dir, secret, groupNum, b64.encodeToString(hashB), b64.encodeToString(le32(guid)))
    }

    private fun le32(words: IntArray): ByteArray =
        ByteBuffer.allocate(16).order(ByteOrder.LITTLE_ENDIAN).apply { words.forEach { putInt(it) } }.array()

    override fun equals(other: Any?) = other is EpicChunk && guid.contentEquals(other.guid)
    override fun hashCode() = guid.contentHashCode()
}

data class EpicChunkPart(val guidKey: String, val offset: Int, val size: Int)

data class EpicFile(val name: String, val sha1: ByteArray, val parts: List<EpicChunkPart>, val symlink: String?) {
    val size: Long get() = parts.sumOf { it.size.toLong() }
}

class EpicManifest(val featureLevel: Int, val chunks: Map<String, EpicChunk>, val files: List<EpicFile>) {

    companion object {
        private const val MAGIC = 0x44BEC00C

        /** Parses a binary (or JSON) Epic manifest. Encrypted manifests aren't supported. */
        fun parse(data: ByteArray): EpicManifest =
            if (data.isNotEmpty() && data[0] == '{'.code.toByte()) parseJson(data) else parseBinary(data)

        private fun parseBinary(raw: ByteArray): EpicManifest {
            val h = ByteBuffer.wrap(raw).order(ByteOrder.LITTLE_ENDIAN)
            if (h.int != MAGIC) throw IOException("Not an Epic manifest")
            val headerSize = h.int
            h.int // size_uncompressed
            val sizeCompressed = h.int
            val sha = ByteArray(20).also { h.get(it) }
            val storedAs = h.get().toInt() and 0xFF
            h.int // version
            if (storedAs and 0x2 != 0) throw IOException("Encrypted Epic manifests aren't supported")
            var body = raw.copyOfRange(headerSize, raw.size)
            if (storedAs and 0x1 != 0) {
                body = GogClient.inflate(body.copyOfRange(0, sizeCompressed.coerceAtMost(body.size)), body.size * 4)
            }
            if (!MessageDigest.getInstance("SHA-1").digest(body).contentEquals(sha)) {
                throw IOException("Epic manifest checksum mismatch")
            }
            val b = ByteBuffer.wrap(body).order(ByteOrder.LITTLE_ENDIAN)

            // Manifest Meta
            val metaStart = b.position()
            val metaSize = b.int
            val dataVersion = b.get().toInt() and 0xFF
            val featureLevel = b.int
            b.get() // is_file_data
            b.int // app_id
            repeat(4) { b.fstring() } // app_name, build_version, launch_exe, launch_command
            repeat(b.int) { b.fstring() } // prereq_ids
            repeat(3) { b.fstring() } // prereq_name, prereq_path, prereq_args
            if (dataVersion >= 1) b.fstring() // build_id
            if (dataVersion >= 2) repeat(2) { b.fstring() } // uninstall action
            b.position(metaStart + metaSize)

            // Chunk Data List (column-wise)
            val cdlStart = b.position()
            val cdlSize = b.int
            b.get() // version
            val nChunks = b.int
            val guids = Array(nChunks) { IntArray(4) { b.int } }
            val hashes = LongArray(nChunks) { b.long }
            repeat(nChunks) { b.position(b.position() + 20) } // sha
            val groups = IntArray(nChunks) { b.get().toInt() and 0xFF }
            val windows = IntArray(nChunks) { b.int }
            val fileSizes = LongArray(nChunks) { b.long }
            var secrets: Array<IntArray>? = null
            if (featureLevel >= 22) {
                secrets = Array(nChunks) { IntArray(4) { b.int } }
                repeat(nChunks) { b.int } // window_size_compressed
                repeat(nChunks) { b.position(b.position() + 16) } // encryption tags
            }
            b.position(cdlStart + cdlSize)
            val chunks = (0 until nChunks).associate { i ->
                val c = EpicChunk(guids[i], hashes[i], groups[i], windows[i], fileSizes[i], secrets?.get(i))
                c.key to c
            }

            // File Manifest List (column-wise)
            val fmlStart = b.position()
            val fmlSize = b.int
            b.get() // version
            val nFiles = b.int
            val names = Array(nFiles) { b.fstring() }
            val links = Array(nFiles) { b.fstring() }
            val shas = Array(nFiles) { ByteArray(20).also { b.get(it) } }
            repeat(nFiles) { b.get() } // flags
            repeat(nFiles) { repeat(b.int) { b.fstring() } } // install tags
            val parts = Array(nFiles) {
                List(b.int) {
                    val start = b.position()
                    val partSize = b.int
                    val guid = IntArray(4) { b.int }
                    val offset = b.int
                    val size = b.int
                    b.position(start + partSize)
                    EpicChunkPart(guid.joinToString("") { "%08X".format(it) }, offset, size)
                }
            }
            b.position(fmlStart + fmlSize)
            val files = (0 until nFiles).map { i ->
                EpicFile(names[i].replace('\\', '/'), shas[i], parts[i], links[i].ifEmpty { null })
            }
            return EpicManifest(featureLevel, chunks, files)
        }

        /** Legendary's FString: positive = ASCII with NUL, negative = UTF-16LE with NUL. */
        private fun ByteBuffer.fstring(): String {
            val len = int
            return when {
                len > 0 -> ByteArray(len).also { get(it) }.decodeToString(0, len - 1)
                len < 0 -> {
                    val bytes = ByteArray(-len * 2).also { get(it) }
                    String(bytes, 0, bytes.size - 2, Charsets.UTF_16LE)
                }
                else -> ""
            }
        }

        // ---------------------------------------------------------- JSON manifests

        /** Old JSON manifests store numbers as 3-digit-per-byte little-endian decimal blobs. */
        private fun blob(s: String): Long {
            var v = 0L
            var shift = 0
            var i = 0
            while (i + 3 <= s.length) {
                v = v or (s.substring(i, i + 3).toLong() shl shift)
                shift += 8; i += 3
            }
            return v
        }

        private fun guidWords(hex: String) = IntArray(4) { hex.substring(it * 8, it * 8 + 8).toLong(16).toInt() }

        private fun parseJson(data: ByteArray): EpicManifest {
            val j = Json.parseToJsonElement(data.decodeToString()).jsonObject
            val featureLevel = blob(j["ManifestFileVersion"]!!.jsonPrimitive.content).toInt()
            val hashList = j["ChunkHashList"]!!.jsonObject
            val groups = j["DataGroupList"]!!.jsonObject
            val sizes = j["ChunkFilesizeList"]!!.jsonObject
            val chunks = hashList.keys.associate { hex ->
                val c = EpicChunk(
                    guid = guidWords(hex),
                    hash = blob(hashList[hex]!!.jsonPrimitive.content),
                    groupNum = blob(groups[hex]!!.jsonPrimitive.content).toInt(),
                    windowSize = 1 shl 20,
                    fileSize = blob(sizes[hex]!!.jsonPrimitive.content),
                )
                c.key to c
            }
            val files = j["FileManifestList"]!!.jsonArray.map { e ->
                val f = e.jsonObject
                val shaBlob = f["FileHash"]!!.jsonPrimitive.content
                val sha = ByteArray(20) { shaBlob.substring(it * 3, it * 3 + 3).toInt().toByte() }
                val parts = f["FileChunkParts"]!!.jsonArray.map { p ->
                    val o: JsonObject = p.jsonObject
                    EpicChunkPart(
                        guidKey = o["Guid"]!!.jsonPrimitive.content.uppercase(),
                        offset = blob(o["Offset"]!!.jsonPrimitive.content).toInt(),
                        size = blob(o["Size"]!!.jsonPrimitive.content).toInt(),
                    )
                }
                EpicFile(f["Filename"]!!.jsonPrimitive.content.replace('\\', '/'), sha, parts, null)
            }
            return EpicManifest(featureLevel, chunks, files)
        }

        // ------------------------------------------------------------------ chunks

        private const val CHUNK_MAGIC = 0xB1FE3AA2.toInt()

        /** Extracts (and inflates) the data from a downloaded .chunk file. */
        fun chunkData(raw: ByteArray): ByteArray {
            val b = ByteBuffer.wrap(raw).order(ByteOrder.LITTLE_ENDIAN)
            if (b.int != CHUNK_MAGIC) throw IOException("Not an Epic chunk")
            b.int // header_version
            val headerSize = b.int
            val compressedSize = b.int
            b.position(b.position() + 16 + 8) // guid, hash
            val storedAs = b.get().toInt() and 0xFF
            if (storedAs and 0x2 != 0) throw IOException("Encrypted Epic chunks aren't supported")
            val data = raw.copyOfRange(headerSize, (headerSize + compressedSize).coerceAtMost(raw.size))
            return if (storedAs and 0x1 != 0) GogClient.inflate(data, 1 shl 20) else data
        }
    }
}
