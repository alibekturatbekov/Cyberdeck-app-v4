package com.cyberdeck.bridge

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import java.io.File
import java.io.FileOutputStream

/** Готовит снимок камеры для Gemini: «Скан» (как на веб-странице камеры) или оригинал + миниатюра для экрана приложения. */
object PhotoPrep {
    class Prepared(val file: File, val thumb: Bitmap?, val width: Int, val height: Int, val bytes: Int, val scanned: Boolean)

    private const val MAX_SIDE = 2048          // для режима «Оригинал»
    private const val MAX_SCAN_PIXELS = 6_500_000

    fun isJpeg(b: ByteArray): Boolean =
        b.size > 1000 && b[0] == 0xFF.toByte() && b[1] == 0xD8.toByte() &&
            b[b.size - 2] == 0xFF.toByte() && b[b.size - 1] == 0xD9.toByte()

    private fun thumbOf(b: Bitmap): Bitmap? = try {
        val k = 360f / maxOf(b.width, b.height)
        if (k >= 1f) b.copy(Bitmap.Config.ARGB_8888, false)
        else Bitmap.createScaledBitmap(b, (b.width * k).toInt().coerceAtLeast(1), (b.height * k).toInt().coerceAtLeast(1), true)
    } catch (_: Throwable) { null }

    fun prepare(ctx: Context, jpeg: ByteArray, id: Long, scan: Boolean): Prepared {
        val dir = PhotoProvider.dir(ctx)
        dir.listFiles()?.forEach { try { it.delete() } catch (_: Exception) {} }   // в кэше храним только текущий снимок

        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeByteArray(jpeg, 0, jpeg.size, bounds)
        val w = bounds.outWidth
        val h = bounds.outHeight
        if (w <= 0 || h <= 0) throw IllegalStateException("файл не похож на JPEG")

        if (scan) {
            try { return prepareScan(dir, jpeg, id, w, h) }
            catch (e: OutOfMemoryError) { AppLog.i("«Скан»: не хватило памяти — отправляю оригинал") }
            catch (e: Exception) { AppLog.i("«Скан»: сбой (${e.message}) — отправляю оригинал") }
        }
        return prepareOriginal(dir, jpeg, id, w, h)
    }

    private fun prepareScan(dir: File, jpeg: ByteArray, id: Long, w: Int, h: Int): Prepared {
        var sample = 1
        while ((w / sample).toLong() * (h / sample) > MAX_SCAN_PIXELS) sample *= 2
        val src = BitmapFactory.decodeByteArray(jpeg, 0, jpeg.size, BitmapFactory.Options().apply {
            inSampleSize = sample; inPreferredConfig = Bitmap.Config.ARGB_8888
        }) ?: throw IllegalStateException("не удалось декодировать фото")
        val sc = try { ScanFilter.scan(src) } finally { src.recycle() }
        val out = File(dir, "cam_${id}_scan.jpg")
        FileOutputStream(out).use { sc.compress(Bitmap.CompressFormat.JPEG, 95, it) }   // как на странице камеры: качество 0.95
        val thumb = thumbOf(sc)
        val res = Prepared(out, thumb, sc.width, sc.height, out.length().toInt(), true)
        sc.recycle()
        return res
    }

    private fun prepareOriginal(dir: File, jpeg: ByteArray, id: Long, w: Int, h: Int): Prepared {
        val out = File(dir, "cam_$id.jpg")
        var outBytes = jpeg.size
        var ow = w
        var oh = h
        if (maxOf(w, h) <= MAX_SIDE) {
            FileOutputStream(out).use { it.write(jpeg) }           // родное качество камеры, ничего не пережимаем
        } else {
            var sample = 1
            while (maxOf(w, h) / (sample * 2) >= MAX_SIDE) sample *= 2
            val full = BitmapFactory.decodeByteArray(jpeg, 0, jpeg.size, BitmapFactory.Options().apply { inSampleSize = sample })
                ?: throw IllegalStateException("не удалось декодировать фото")
            val k = MAX_SIDE.toFloat() / maxOf(full.width, full.height)
            val scaled = if (k < 1f) Bitmap.createScaledBitmap(full, (full.width * k).toInt(), (full.height * k).toInt(), true) else full
            FileOutputStream(out).use { scaled.compress(Bitmap.CompressFormat.JPEG, 92, it) }
            ow = scaled.width; oh = scaled.height
            outBytes = out.length().toInt()
            if (scaled !== full) scaled.recycle()
            full.recycle()
        }
        var thumb: Bitmap? = null
        try {
            var s = 1
            while (maxOf(w, h) / (s * 2) >= 360) s *= 2
            thumb = BitmapFactory.decodeByteArray(jpeg, 0, jpeg.size, BitmapFactory.Options().apply { inSampleSize = s })
        } catch (_: Throwable) {}
        return Prepared(out, thumb, ow, oh, outBytes, false)
    }
}
