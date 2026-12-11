package com.cyberdeck.bridge

import java.net.URLEncoder

/** Разговор с дисплеем (CyberdeckOS) — новые маршруты /api/ai и /api/aiinfo из обновлённой прошивки. */
object DisplayApi {
    class Info(val app: Int, val preset: Int, val waiting: Boolean)

    private fun q(s: String) = URLEncoder.encode(s, "UTF-8")
    private fun pin() = q(Cfg.pin)

    private val RE_APP = Regex("\"app\":(\\d+)")
    private val RE_P = Regex("\"p\":(\\d+)")
    private val RE_WAIT = Regex("\"wait\":(\\d)")

    /** Какое приложение открыто на дисплее и какой режим выбран в AI (кнопка A). null — старая прошивка/нет связи. */
    fun info(ip: String): Info? {
        val r = Net.get("http://$ip/api/aiinfo?pin=${pin()}", 1500, 2500, 512) ?: return null
        if (r.code != 200) return null
        val t = r.text()
        val app = RE_APP.find(t)?.groupValues?.get(1)?.toIntOrNull() ?: return null
        val p = RE_P.find(t)?.groupValues?.get(1)?.toIntOrNull() ?: 0
        val w = RE_WAIT.find(t)?.groupValues?.get(1) == "1"
        return Info(app, p.coerceIn(0, 6), w)
    }

    /** Этап для экрана ожидания на дисплее: 5 — телефон получил фото, 6 — спрашиваю Gemini, 7 — Gemini думает. */
    fun stage(ip: String, n: Int) {
        Net.get("http://$ip/api/ai?pin=${pin()}&stage=$n", 1200, 1800, 256)
    }

    /** Короткая ошибка (латиница, до ~17 символов) — дисплей покажет её в окне AI ERROR. */
    fun error(ip: String, msg: String) {
        Net.get("http://$ip/api/ai?pin=${pin()}&err=${q(msg.take(17))}", 1200, 1800, 256)
    }

    /** Отправить ответ. Возвращает null при успехе, иначе текст причины. */
    fun answer(ip: String, text: String, preset: Int): String? {
        var last = "нет связи с дисплеем"
        for (attempt in 1..3) {
            val r = Net.post("http://$ip/api/ai?pin=${pin()}&p=$preset", text, 3000, 8000, 512)
            if (r != null) {
                if (r.code == 200) return null
                last = when (r.code) {
                    404 -> "прошивка дисплея старая — залейте обновлённый CyberdeckOS_CAM1.ino"
                    401 -> "неверный PIN дисплея"
                    503 -> "у дисплея не хватает памяти"
                    else -> "дисплей ответил ${r.code}"
                }
                if (r.code == 404 || r.code == 401) return last
            }
            try { Thread.sleep(1500) } catch (_: InterruptedException) { return "прервано" }
        }
        return last
    }
}
