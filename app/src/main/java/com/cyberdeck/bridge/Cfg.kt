package com.cyberdeck.bridge

import android.content.Context
import android.content.SharedPreferences

/** Настройки приложения (SharedPreferences). */
object Cfg {
    private val sp: SharedPreferences
        get() = BridgeApp.ctx.getSharedPreferences("bridge", Context.MODE_PRIVATE)

    /** Отправлять в Gemini каждое новое фото камеры автоматически. */
    var autoSend: Boolean
        get() = sp.getBoolean("auto", true)
        set(v) { sp.edit().putBoolean("auto", v).apply() }

    /** Режим по умолчанию (когда фото сделано не из приложения AI на дисплее). 0..6 как на дисплее. */
    var preset: Int
        get() = sp.getInt("preset2", 4).coerceIn(0, 6)      // 4 = SOLVE (решение задач)
        set(v) { sp.edit().putInt("preset2", v).apply() }

    var custom: String
        get() = sp.getString("custom", "") ?: ""
        set(v) { sp.edit().putString("custom", v).apply() }

    /** PIN веб-пульта дисплея (WEB_PIN в прошивке). */
    var pin: String
        get() = sp.getString("pin", "1234") ?: "1234"
        set(v) { sp.edit().putString("pin", v).apply() }

    /** Что отправлять в Gemini: 0 = «Скан» (как на веб-странице камеры), 1 = оригинал с камеры. */
    var sendMode: Int
        get() = sp.getInt("sendMode", 0).coerceIn(0, 1)
        set(v) { sp.edit().putInt("sendMode", v).apply() }

    /** Дополнительно следить за камерой раз в 5 с (для фото, снятых не кнопкой на дисплее). По умолчанию выкл. */
    var poll: Boolean
        get() = sp.getBoolean("poll", false)
        set(v) { sp.edit().putBoolean("poll", v).apply() }

    var camManual: String
        get() = sp.getString("camManual", "") ?: ""
        set(v) { sp.edit().putString("camManual", v.trim()).apply() }

    var dispManual: String
        get() = sp.getString("dispManual", "") ?: ""
        set(v) { sp.edit().putString("dispManual", v.trim()).apply() }

    var camLast: String
        get() = sp.getString("camLast", "") ?: ""
        set(v) { sp.edit().putString("camLast", v).apply() }

    var dispLast: String
        get() = sp.getString("dispLast", "") ?: ""
        set(v) { sp.edit().putString("dispLast", v).apply() }

    /** Пользователь включил мост (чтобы сервис поднялся сам, если систему его остановила). */
    var wantRun: Boolean
        get() = sp.getBoolean("wantRun", false)
        set(v) { sp.edit().putBoolean("wantRun", v).apply() }
}
