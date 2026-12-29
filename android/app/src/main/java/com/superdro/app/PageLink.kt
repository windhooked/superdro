package com.superdro.app

import com.superdro.app.serial.ConnectionState
import org.json.JSONObject

/**
 * Passes the controller's lines on to the page. Positions come faster than a screen needs
 * them, so only the latest goes out with each [flush]; everything else goes at once.
 */
class PageLink(private val deliver: (String) -> Unit) {

    private var position: String? = null

    @Synchronized
    fun onLine(line: String) {
        if (isPosition(line)) position = line else deliver(line)
    }

    @Synchronized
    fun flush() {
        position?.let(deliver)
        position = null
    }

    @Synchronized
    fun onConnection(state: ConnectionState) {
        position = null
        deliver(
            JSONObject()
                .put("meta", "connected")
                .put("serial", state == ConnectionState.CONNECTED)
                .put("port", "USB")
                .toString()
        )
    }

    companion object {
        /** The page needs CSS that older versions do not have. */
        const val MIN_WEBVIEW = 111

        private fun isPosition(line: String) = line.startsWith("{\"pos\"")

        /** The line travels as text: whatever arrives on the cable is never run as a script. */
        fun script(line: String) = "window.fromMachine && window.fromMachine(${JSONObject.quote(line)})"

        fun tooOld(webViewVersion: String?): Boolean {
            val major = webViewVersion?.substringBefore('.')?.toIntOrNull() ?: return false
            return major < MIN_WEBVIEW
        }
    }
}
