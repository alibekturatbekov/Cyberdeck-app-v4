package com.cyberdeck.bridge

import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.ServerSocket
import java.net.Socket
import java.util.concurrent.atomic.AtomicInteger

/**
 * Ретранслятор TCP: дисплей -> телефон -> камера.
 *
 * Телефон (точка доступа) всегда достаёт до камеры, но многие телефоны запрещают клиентам точки доступа
 * общаться друг с другом (изоляция клиентов). Тогда дисплей не может открыть видео напрямую и видит «NO SIGNAL».
 * Прошивка дисплея при этом стучится на телефон: порт 8780 -> камера:80, порт 8782 -> камера:82, а здесь байты
 * просто пересылаются в обе стороны. Пересылка идёт только на известный адрес камеры и только для адресов локальной сети.
 */
class Relay(private val target: () -> String?) {
    @Volatile private var running = false
    private val servers = ArrayList<ServerSocket>()
    private val active = AtomicInteger(0)

    @Synchronized
    fun start() {
        if (running) return
        running = true
        for ((local, remote) in listOf(8780 to 80, 8782 to 82)) {
            Thread({ acceptLoop(local, remote) }, "relay$local").apply { isDaemon = true; start() }
        }
    }

    @Synchronized
    fun stop() {
        running = false
        for (s in servers) try { s.close() } catch (_: Exception) {}
        servers.clear()
    }

    private fun acceptLoop(localPort: Int, remotePort: Int) {
        while (running) {
            var s: ServerSocket? = null
            try {
                s = ServerSocket()
                s.reuseAddress = true
                s.bind(InetSocketAddress(localPort))
                synchronized(this) { servers.add(s) }
                AppLog.i("ретранслятор: порт $localPort -> камера:$remotePort")
                while (running) {
                    val c = s.accept()
                    if (active.get() >= 8) { try { c.close() } catch (_: Exception) {}; continue }
                    Thread({ serve(c, remotePort) }, "relay-conn").apply { isDaemon = true; start() }
                }
            } catch (e: Exception) {
                if (running) {
                    AppLog.i("ретранслятор $localPort: ${e.message}")
                    try { Thread.sleep(3000) } catch (_: InterruptedException) { return }
                }
            } finally {
                try { s?.close() } catch (_: Exception) {}
            }
        }
    }

    private fun serve(c: Socket, remotePort: Int) {
        active.incrementAndGet()
        var up: Socket? = null
        try {
            val src = c.inetAddress
            if (!(src.isSiteLocalAddress || src.isLinkLocalAddress)) { c.close(); return }
            val ip = target()
            if (ip == null || !Regex("^\\d{1,3}(\\.\\d{1,3}){3}$").matches(ip)) { c.close(); return }
            val dst = InetAddress.getByName(ip)
            if (!(dst.isSiteLocalAddress || dst.isLinkLocalAddress)) { c.close(); return }
            up = Socket()
            up.connect(InetSocketAddress(dst, remotePort), 2500)
            up.tcpNoDelay = true; c.tcpNoDelay = true
            up.soTimeout = 60_000; c.soTimeout = 60_000
            val u: Socket = up
            val t = Thread({ pump(c, u) }, "relay-up")
            t.isDaemon = true; t.start()
            pump(u, c)
            t.join(500)
        } catch (_: Throwable) {
        } finally {
            try { c.close() } catch (_: Exception) {}
            try { up?.close() } catch (_: Exception) {}
            active.decrementAndGet()
        }
    }

    /** Пересылает байты from -> to до конца соединения, потом закрывает обе стороны. */
    private fun pump(from: Socket, to: Socket) {
        val buf = ByteArray(4096)
        try {
            val i = from.getInputStream()
            val o = to.getOutputStream()
            while (true) {
                val n = i.read(buf)
                if (n < 0) break
                o.write(buf, 0, n)
                o.flush()
            }
        } catch (_: Throwable) {
        } finally {
            try { from.close() } catch (_: Exception) {}
            try { to.close() } catch (_: Exception) {}
        }
    }
}
