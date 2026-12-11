package com.cyberdeck.bridge

import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.ServerSocket
import java.net.Socket

/**
 * Крошечный приёмник уведомлений от дисплея: «снято новое фото». Дисплей сам стучится на телефон (шлюз точки доступа),
 * поэтому приложению не нужно ничего опрашивать и сканировать сеть — пока фото не снято, телефон молчит.
 *   GET /photo?id=N&sz=БАЙТ&cam=IP&pin=PIN&ai=0|1&p=РЕЖИМ
 */
class PushServer(
    private val onPhoto: (src: String, cam: String, id: Long, size: Long, ai: Boolean, preset: Int) -> Unit,
    private val onHello: (role: String, ip: String) -> Unit,
    private val camIp: () -> String?,
    private val onState: () -> Unit
) {
    @Volatile var running = false; private set
    @Volatile var error: String? = null; private set
    @Volatile var listening = false; private set
    private var server: ServerSocket? = null
    private var thread: Thread? = null

    fun start() {
        if (running) return
        running = true
        thread = Thread({ loop() }, "push").apply { isDaemon = true; start() }
    }

    fun stop() {
        running = false
        listening = false
        try { server?.close() } catch (_: Exception) {}
        thread?.interrupt()
        thread = null
    }

    private fun loop() {
        while (running) {
            var s: ServerSocket? = null
            try {
                s = ServerSocket()
                s.reuseAddress = true
                s.bind(InetSocketAddress(PORT))
                server = s
                error = null; listening = true; onState()
                AppLog.i("приёмник слушает порт $PORT")
                while (running) {
                    val c = s.accept()
                    try { handle(c) } catch (_: Throwable) {} finally { try { c.close() } catch (_: Exception) {} }
                }
            } catch (e: Exception) {
                if (running) {
                    listening = false
                    error = "порт $PORT занят или недоступен (${e.message})"
                    AppLog.i("приёмник: $error"); onState()
                    try { Thread.sleep(3000) } catch (_: InterruptedException) { return }
                }
            } finally {
                try { s?.close() } catch (_: Exception) {}
            }
        }
    }

    private fun isPrivate(a: InetAddress): Boolean = a.isSiteLocalAddress || a.isLoopbackAddress || a.isLinkLocalAddress

    private fun reply(c: Socket, code: String, body: String) {
        val b = body.toByteArray(Charsets.UTF_8)
        val head = "HTTP/1.1 $code\r\nContent-Type: text/plain\r\nContent-Length: ${b.size}\r\nConnection: close\r\n\r\n"
        val o = c.getOutputStream()
        o.write(head.toByteArray(Charsets.ISO_8859_1)); o.write(b); o.flush()
    }

    private fun handle(c: Socket) {
        c.soTimeout = 2000
        val src = c.inetAddress
        if (!isPrivate(src)) { reply(c, "403 Forbidden", "no"); return }
        val inp = c.getInputStream()
        val buf = ByteArray(4096)
        var n = 0
        while (n < buf.size) {
            val r = inp.read(buf, n, buf.size - n)
            if (r < 0) break
            n += r
            if (n >= 4 && String(buf, maxOf(0, n - 4), minOf(4, n), Charsets.ISO_8859_1).endsWith("\r\n\r\n")) break
        }
        val first = String(buf, 0, n, Charsets.ISO_8859_1).substringBefore("\r\n")
        val parts = first.split(' ')
        if (parts.size < 2 || parts[0] != "GET") { reply(c, "400 Bad Request", "bad"); return }
        val path = parts[1].substringBefore('?')
        if (path == "/ping") { reply(c, "200 OK", "ok"); return }

        val q = HashMap<String, String>()
        for (kv in parts[1].substringAfter('?', "").split('&')) {
            val k = kv.substringBefore('=')
            if (k.isNotEmpty()) q[k] = kv.substringAfter('=', "")
        }
        val ipRe = Regex("^\\d{1,3}(\\.\\d{1,3}){3}$")
        if (path == "/hello") {            // камера сообщает свой адрес (раз в минуту)
            val ip = q["ip"] ?: ""
            val ok = q["role"] == "cam" && ipRe.matches(ip) &&
                try { isPrivate(InetAddress.getByName(ip)) } catch (_: Exception) { false }
            if (!ok) { reply(c, "400 Bad Request", "bad"); return }
            reply(c, "200 OK", "ok")
            onHello("cam", ip)
            return
        }
        if (path == "/cam") {              // дисплей спрашивает адрес камеры (вместо ненадёжного mDNS)
            val ip = camIp()
            if (ip != null) reply(c, "200 OK", ip) else reply(c, "404 Not Found", "no")
            return
        }
        if (path != "/photo") { reply(c, "404 Not Found", "no"); return }

        val pin = q["pin"] ?: ""
        if (pin.isNotEmpty() && pin != Cfg.pin) {
            AppLog.i("уведомление от ${src.hostAddress} отклонено: PIN дисплея не совпадает с PIN в приложении")
            reply(c, "403 Forbidden", "pin"); return
        }
        val cam = q["cam"] ?: ""
        val camOk = ipRe.matches(cam) &&
            try { isPrivate(InetAddress.getByName(cam)) } catch (_: Exception) { false }
        if (!camOk) { reply(c, "400 Bad Request", "cam"); return }
        val id = q["id"]?.toLongOrNull() ?: 0L
        val size = q["sz"]?.toLongOrNull() ?: 0L
        val ai = q["ai"] == "1"
        val preset = (q["p"]?.toIntOrNull() ?: 0).coerceIn(0, 6)
        reply(c, "200 OK", "ok")
        onPhoto(src.hostAddress ?: "", cam, id, size, ai, preset)
    }

    companion object { const val PORT = 8765 }
}
