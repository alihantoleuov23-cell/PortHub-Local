package dev.porthub.security

import android.webkit.CookieManager
import android.webkit.WebStorage

/**
 * Forgets the store sessions PortHub's sign-in pages (GOG, Epic) left in the WebView, so signing out
 * really signs out and the next "Sign in" asks for the account again. Call on the main thread.
 */
fun clearWebSignIns() {
    runCatching {
        CookieManager.getInstance().removeAllCookies(null)
        CookieManager.getInstance().flush()
        WebStorage.getInstance().deleteAllData()
    }
}
