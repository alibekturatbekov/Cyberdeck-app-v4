package com.cyberdeck.bridge

/** Камера: единственный запрос — GET /status (нужен только в необязательном режиме слежения). */
object CamApi {
    class CamStatus(val photo: Long, val size: Long, val uptime: Long, val rssi: Int)

    private val RE_PHOTO = Regex("\"photo\":(\\d+)")
    private val RE_PS = Regex("\"ps\":(\\d+)")
    private val RE_UP = Regex("\"uptime\":(\\d+)")
    private val RE_RSSI = Regex("\"rssi\":(-?\\d+)")

    fun camStatus(ip: String, connectMs: Int = 1200, readMs: Int = 2500): CamStatus? {
        val r = Net.get("http://$ip/status", connectMs, readMs, 4096) ?: return null
        if (r.code != 200) return null
        val t = r.text()
        if (!t.contains("\"framesize\"") || !t.contains("\"photo\"")) return null
        val photo = RE_PHOTO.find(t)?.groupValues?.get(1)?.toLongOrNull() ?: return null
        val ps = RE_PS.find(t)?.groupValues?.get(1)?.toLongOrNull() ?: 0L
        val up = RE_UP.find(t)?.groupValues?.get(1)?.toLongOrNull() ?: 0L
        val rssi = RE_RSSI.find(t)?.groupValues?.get(1)?.toIntOrNull() ?: 0
        return CamStatus(photo, ps, up, rssi)
    }
}
