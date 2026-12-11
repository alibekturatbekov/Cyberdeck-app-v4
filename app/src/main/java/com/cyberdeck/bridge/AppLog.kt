package com.cyberdeck.bridge

import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/** Небольшой журнал в памяти (виден на главном экране) + logcat. */
object AppLog {
    private val buf = ArrayDeque<String>()
    private val fmt = SimpleDateFormat("HH:mm:ss", Locale.US)

    @Volatile var dump: String = ""

    @Synchronized
    fun i(msg: String) {
        buf.addLast(fmt.format(Date()) + "  " + msg)
        while (buf.size > 250) buf.removeFirst()
        try { android.util.Log.i("CDBridge", msg) } catch (_: Throwable) {}
    }

    @Synchronized
    fun text(last: Int = 60): String = buf.toList().takeLast(last).joinToString("\n")
}
