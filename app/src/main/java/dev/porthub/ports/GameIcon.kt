package dev.porthub.ports

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Rect
import android.util.Log
import dev.porthub.steam.SteamManager
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import okhttp3.OkHttpClient
import okhttp3.Request
import java.io.ByteArrayOutputStream

/** Launcher icons for the game apps PortHub builds, from the game's Steam art. */
class GameIcon(private val steam: SteamManager, private val http: OkHttpClient) {

    /**
     * A [SIZE]x[SIZE] PNG for Steam app [appId]: its Steam client icon, or else the middle of its store header.
     * Null if neither can be fetched (the game app then keeps PortHub's placeholder).
     */
    suspend fun forSteamApp(appId: Int): ByteArray? = withContext(Dispatchers.IO) {
        val icon = steam.clientIconUrl(appId)?.let(::fetchBitmap)
        val bitmap = icon ?: fetchBitmap(
            "https://shared.cloudflare.steamstatic.com/store_item_assets/steam/apps/$appId/header.jpg",
        )
        bitmap?.let { squarePng(it) }
    }

    /** Android decodes .ico files too, taking the largest image in them. */
    private fun fetchBitmap(url: String): Bitmap? = runCatching {
        http.newCall(Request.Builder().url(url).build()).execute().use { r ->
            check(r.isSuccessful) { "HTTP ${r.code}" }
            val bytes = r.body!!.bytes()
            BitmapFactory.decodeByteArray(bytes, 0, bytes.size)
        }
    }.onFailure { Log.w(TAG, "icon $url: ${it.message}") }.getOrNull()

    private fun squarePng(src: Bitmap): ByteArray {
        val side = minOf(src.width, src.height)
        val from = Rect((src.width - side) / 2, (src.height - side) / 2, (src.width + side) / 2, (src.height + side) / 2)
        val out = Bitmap.createBitmap(SIZE, SIZE, Bitmap.Config.ARGB_8888)
        Canvas(out).drawBitmap(src, from, Rect(0, 0, SIZE, SIZE), Paint(Paint.FILTER_BITMAP_FLAG))
        return ByteArrayOutputStream().also { out.compress(Bitmap.CompressFormat.PNG, 100, it) }.toByteArray()
    }

    companion object {
        private const val TAG = "GameIcon"
        const val SIZE = 192
    }
}
