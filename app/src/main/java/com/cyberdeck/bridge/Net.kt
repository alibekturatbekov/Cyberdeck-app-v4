package com.cyberdeck.bridge

import java.io.ByteArrayOutputStream
import java.io.IOException
import java.io.InputStream
import java.net.HttpURLConnection
import java.net.URL

/** Минимальный HTTP-клиент: короткие таймауты, Connection: close, ограничение размера ответа. */
object Net {
    class Resp(val code: Int, val body: ByteArray, val headers: Map<String, String>) {
        fun text(): String = String(body, Charsets.UTF_8)
    }

    fun get(url: String, connectMs: Int = 1500, readMs: Int = 3000, maxBytes: Int = 64 * 1024): Resp? =
        request("GET", url, null, connectMs, readMs, maxBytes)

    fun post(url: String, text: String, connectMs: Int = 3000, readMs: Int = 8000, maxBytes: Int = 4096): Resp? =
        request("POST", url, text, connectMs, readMs, maxBytes)

    private fun request(method: String, url: String, body: String?, connectMs: Int, readMs: Int, maxBytes: Int): Resp? {
        var c: HttpURLConnection? = null
        try {
            c = URL(url).openConnection() as HttpURLConnection
            c.requestMethod = method
            c.connectTimeout = connectMs
            c.readTimeout = readMs
            c.useCaches = false
            c.instanceFollowRedirects = false
            c.setRequestProperty("Connection", "close")
            if (body != null) {
                val b = body.toByteArray(Charsets.UTF_8)
                c.doOutput = true
                c.setFixedLengthStreamingMode(b.size)
                c.setRequestProperty("Content-Type", "text/plain; charset=utf-8")
                c.outputStream.use { it.write(b) }
            }
            val code = c.responseCode
            val stream: InputStream? = if (code >= 400) c.errorStream else c.inputStream
            val data = if (stream != null) stream.use { readLimited(it, maxBytes) } else ByteArray(0)
            val h = HashMap<String, String>()
            for ((k, v) in c.headerFields) {
                if (k != null && v != null && v.isNotEmpty()) h[k.lowercase()] = v.last()
            }
            return Resp(code, data, h)
        } catch (e: Exception) {
            return null
        } finally {
            try { c?.disconnect() } catch (_: Exception) {}
        }
    }

    private fun readLimited(s: InputStream, max: Int): ByteArray {
        val out = ByteArrayOutputStream(minOf(max, 32 * 1024))
        val buf = ByteArray(16 * 1024)
        var total = 0
        while (true) {
            val n = s.read(buf)
            if (n < 0) break
            total += n
            if (total > max) throw IOException("response too large")
            out.write(buf, 0, n)
        }
        return out.toByteArray()
    }
}
