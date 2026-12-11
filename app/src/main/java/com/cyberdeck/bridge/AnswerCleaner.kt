package com.cyberdeck.bridge

/** Приводит ответ Gemini к виду, удобному для OLED 128x64: без Markdown-мусора, не длиннее лимита прошивки. */
object AnswerCleaner {
    private const val MAX_BYTES = 5800   // прошивка принимает до 6000 байт

    fun clean(src: String): String {
        var t = src.replace("\r", "").replace("\u00A0", " ")
        t = t.replace(Regex("```[A-Za-z0-9_+-]*\\n?"), "")
        t = t.replace("**", "").replace("__", "")
        val out = ArrayList<String>()
        for (raw in t.split('\n')) {
            var l = raw.trimEnd()
            l = l.replace(Regex("^\\s*#{1,6}\\s+"), "")
            l = l.replace(Regex("^(\\s*)[*•]\\s+"), "$1- ")
            l = l.replace("`", "")
            out.add(l)
        }
        t = out.joinToString("\n").replace(Regex("\\n{3,}"), "\n\n").trim()
        return cutBytes(t, MAX_BYTES)
    }

    private fun cutBytes(s: String, max: Int): String {
        if (s.toByteArray(Charsets.UTF_8).size <= max) return s
        var end = s.length
        while (end > 0 && s.substring(0, end).toByteArray(Charsets.UTF_8).size > max - 3) {
            end -= maxOf(1, (end / 50))
        }
        return s.substring(0, end).trimEnd() + "..."
    }
}
