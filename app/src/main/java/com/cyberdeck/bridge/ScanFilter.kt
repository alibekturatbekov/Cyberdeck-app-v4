package com.cyberdeck.bridge

import android.graphics.Bitmap
import kotlin.math.abs
import kotlin.math.floor
import kotlin.math.max
import kotlin.math.min
import kotlin.math.pow

/**
 * Режим «Скан» с веб-страницы камеры (функция render(), mode='scan'), один в один:
 * серый -> оценка фона (блоки 8x8, максимум, два размытия) -> выравнивание освещения -> подавление шума ->
 * резкость -> гамма (контраст). Параметры по умолчанию те же, что у ползунков страницы: шум 6, резкость 12, контраст 40.
 */
object ScanFilter {
    private fun mx(a: FloatArray, w: Int, h: Int, r: Int): FloatArray {
        val t = FloatArray(w * h)
        val o = FloatArray(w * h)
        for (y in 0 until h) for (x in 0 until w) {
            var m = 0f
            for (i in max(0, x - r)..min(w - 1, x + r)) m = max(m, a[y * w + i])
            t[y * w + x] = m
        }
        for (y in 0 until h) for (x in 0 until w) {
            var m = 0f
            for (i in max(0, y - r)..min(h - 1, y + r)) m = max(m, t[i * w + x])
            o[y * w + x] = m
        }
        return o
    }

    private fun bx(a: FloatArray, w: Int, h: Int, r: Int): FloatArray {
        val t = FloatArray(w * h)
        val o = FloatArray(w * h)
        for (y in 0 until h) for (x in 0 until w) {
            var s = 0.0
            var c = 0
            for (i in max(0, x - r)..min(w - 1, x + r)) { s += a[y * w + i]; c++ }
            t[y * w + x] = (s / c).toFloat()
        }
        for (y in 0 until h) for (x in 0 until w) {
            var s = 0.0
            var c = 0
            for (i in max(0, y - r)..min(h - 1, y + r)) { s += t[i * w + x]; c++ }
            o[y * w + x] = (s / c).toFloat()
        }
        return o
    }

    /** Размытие 3x3 (два прохода), края повторяются. t — рабочий буфер, o — результат. */
    private fun blur3(a: FloatArray, w: Int, h: Int, t: FloatArray, o: FloatArray) {
        for (y in 0 until h) {
            val r = y * w
            for (x in 0 until w) {
                t[r + x] = ((a[r + max(0, x - 1)].toDouble() + a[r + x] + a[r + min(w - 1, x + 1)]) / 3.0).toFloat()
            }
        }
        for (y in 0 until h) {
            val u = max(0, y - 1) * w
            val m = y * w
            val l = min(h - 1, y + 1) * w
            for (x in 0 until w) {
                o[m + x] = ((t[u + x].toDouble() + t[m + x] + t[l + x]) / 3.0).toFloat()
            }
        }
    }

    /** Обрабатывает ARGB-пиксели на месте: на выходе серое «отсканированное» изображение. */
    fun process(px: IntArray, w: Int, h: Int, noise: Int = 6, sharp: Int = 12, contrast: Int = 40) {
        val n = w * h
        val g = ByteArray(n)
        for (i in 0 until n) {
            val c = px[i]
            g[i] = ((((c shr 16) and 255) * 77 + ((c shr 8) and 255) * 150 + (c and 255) * 29) shr 8).toByte()
        }

        // --- оценка фона (освещённость листа) ---
        val bs = 8
        val sw = (w + bs - 1) / bs
        val sh = (h + bs - 1) / bs
        var a = FloatArray(sw * sh)
        for (y in 0 until sh) {
            val y1 = min(h, y * bs + bs)
            for (x in 0 until sw) {
                val x1 = min(w, x * bs + bs)
                var t = 0L
                var c = 0
                for (yy in y * bs until y1) {
                    val o = yy * w
                    for (xx in x * bs until x1) { t += g[o + xx].toInt() and 255; c++ }
                }
                a[y * sw + x] = (t.toDouble() / c).toFloat()
            }
        }
        a = bx(bx(mx(a, sw, sh, 3), sw, sh, 3), sw, sh, 3)

        // --- f = яркость / фон (ровный белый лист) ---
        val cx0 = IntArray(w)
        val cx1 = IntArray(w)
        val ctx = FloatArray(w)
        for (x in 0 until w) {
            val fx = max(0.0, min((sw - 1).toDouble(), (x + .5) / bs - .5))
            val x0 = floor(fx).toInt()
            cx0[x] = x0; cx1[x] = min(sw - 1, x0 + 1); ctx[x] = (fx - x0).toFloat()
        }
        val f = FloatArray(n)
        for (y in 0 until h) {
            val fy = max(0.0, min((sh - 1).toDouble(), (y + .5) / bs - .5))
            val y0 = floor(fy).toInt()
            val y1 = min(sh - 1, y0 + 1)
            val ty = (fy - y0).toFloat()
            for (x in 0 until w) {
                val x0 = cx0[x]; val x1 = cx1[x]; val tx = ctx[x]
                val bg = (a[y0 * sw + x0] * (1 - tx) + a[y0 * sw + x1] * tx) * (1 - ty) +
                    (a[y1 * sw + x0] * (1 - tx) + a[y1 * sw + x1] * tx) * ty
                val i = y * w + x
                f[i] = min(255.0, (g[i].toInt() and 255) * 255.0 / max(bg.toDouble(), 1.0)).toFloat()
            }
        }

        // --- шум: в ровных местах заменяем средним, края не трогаем ---
        val t = FloatArray(n)
        val bl = FloatArray(n)
        blur3(f, w, h, t, bl)
        val nt = noise.toDouble()
        for (i in 0 until n) if (abs(f[i].toDouble() - bl[i].toDouble()) < nt) f[i] = bl[i]   // f стал fd

        // --- резкость ---
        blur3(f, w, h, t, bl)                                                                  // bl = b2
        val k = sharp / 10.0
        val gm = 1.0 + contrast / 50.0
        val lut = IntArray(256) { i -> Math.rint(255.0 * (i / 255.0).pow(gm)).toInt().coerceIn(0, 255) }
        for (i in 0 until n) {
            val fd = f[i].toDouble()
            val v = fd + k * (fd - bl[i].toDouble())
            val s = (if (v < 0) 0.0 else if (v > 255) 255.0 else v).toFloat()
            val q = s.toInt()
            val gray = lut[q]
            px[i] = (0xFF shl 24) or (gray shl 16) or (gray shl 8) or gray
        }
    }

    /** Скан-версия снимка. Исходный bitmap не меняется. */
    fun scan(src: Bitmap): Bitmap {
        val w = src.width
        val h = src.height
        val px = IntArray(w * h)
        src.getPixels(px, 0, w, 0, 0, w, h)
        process(px, w, h)
        return Bitmap.createBitmap(px, w, h, Bitmap.Config.ARGB_8888)
    }
}
