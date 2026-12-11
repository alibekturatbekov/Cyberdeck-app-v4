package com.cyberdeck.bridge

import android.accessibilityservice.AccessibilityService
import android.content.ActivityNotFoundException
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import java.io.File

/**
 * Работа с приложением Gemini как человек: «Поделиться» фото -> вставить вопрос -> «Отправить» ->
 * дождаться ответа -> «Копировать» -> забрать текст из буфера обмена.
 * Если кнопки «Копировать» нет — ответ собирается из текста на экране.
 */
object GeminiDriver {
    class Result(val text: String?, val code: String = "", val ru: String = "")

    private val PKGS = UiTree.PKGS
    private const val OVERALL_MS = 150_000L

    @Volatile private var cancelled = false
    fun cancel() { cancelled = true }

    private fun now() = System.currentTimeMillis()
    private fun nap(ms: Long): Boolean {
        return try { Thread.sleep(ms); !cancelled } catch (_: InterruptedException) { false }
    }
    private fun fail(code: String, ru: String) = Result(null, code, ru)

    /** @param onSent вызывается один раз, когда вопрос ушёл и Gemini начал думать. */
    fun ask(ctx: Context, photo: File, prompt: String, onSent: () -> Unit): Result {
        cancelled = false
        val svc: AccessibilityService = GeminiAccessibilityService.instance
            ?: return fail("NO ACCESS", "Служба доступности выключена (включите в настройках)")

        val wl = Screen.hold(ctx, 4 * 60_000L)
        try {
            if (!Screen.ensureUnlocked(ctx, svc)) {
                return fail("PHONE LOCKED", "Экран телефона заблокирован паролем — разблокируйте или уберите блокировку")
            }
            if (!launchShare(ctx, svc, photo, prompt)) {
                return fail("NO GEMINI", "Не удалось открыть Gemini через «Поделиться» (установлено ли приложение Gemini?)")
            }
            return drive(ctx, svc, prompt, onSent)
        } catch (e: Throwable) {
            AppLog.i("Gemini: сбой $e")
            return fail("GEMINI FAIL", "Сбой при работе с Gemini: ${e.javaClass.simpleName}")
        } finally {
            try { svc.performGlobalAction(AccessibilityService.GLOBAL_ACTION_HOME) } catch (_: Throwable) {}
            Screen.release(wl)
        }
    }

    private fun launchShare(ctx: Context, svc: AccessibilityService, photo: File, prompt: String): Boolean {
        val uri = PhotoProvider.uriFor(photo.name)
        for (pkg in PKGS) {
            try { ctx.grantUriPermission(pkg, uri, Intent.FLAG_GRANT_READ_URI_PERMISSION) } catch (_: Throwable) {}
            val i = Intent(Intent.ACTION_SEND).apply {
                type = "image/jpeg"
                putExtra(Intent.EXTRA_STREAM, uri)
                putExtra(Intent.EXTRA_TEXT, prompt)
                setPackage(pkg)
                clipData = ClipData.newRawUri("photo", uri)
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TASK)
            }
            try {
                svc.startActivity(i)
                AppLog.i("Gemini: «Поделиться» открыто ($pkg)")
                return true
            } catch (_: ActivityNotFoundException) {
                AppLog.i("Gemini: $pkg не принимает фото")
            } catch (e: Throwable) {
                AppLog.i("Gemini: $pkg: $e")
            }
        }
        return false
    }

    private fun drive(ctx: Context, svc: AccessibilityService, prompt: String, onSent: () -> Unit): Result {
        val marker = prompt.take(24)
        val t0 = now()
        var state = 0                    // 0 = готовим и отправляем, 1 = ждём ответ
        var lastSet = 0L
        var lastSend = 0L
        var sendTries = 0
        var lastDismiss = 0L
        var sentAt = 0L
        var baseCopies = 0
        var lastHash = 0
        var stableSince = now()
        var sawStop = false
        var sawWindow = false
        var windowSince = 0L
        var lastReport = 0L

        while (now() - t0 < OVERALL_MS) {
            if (cancelled) return fail("CANCELLED", "Остановлено")
            val s = UiTree.snapshot(svc)
            if (s == null) {
                if (!sawWindow && now() - t0 > 20_000) return fail("NO GEMINI UI", "Окно Gemini не появилось")
                if (!nap(300)) return fail("CANCELLED", "Остановлено")
                continue
            }
            if (!sawWindow) { sawWindow = true; windowSince = now() }
            try {
                val input = Labels.pickInput(s.nodes)
                val stop = Labels.findStop(s.nodes)

                if (state == 0) {
                    if (stop != null) {                          // Gemini уже сам начал отвечать
                        state = 1; sentAt = now(); stableSince = now(); baseCopies = Labels.copies(s.nodes).size; onSent()
                    } else if (input == null) {
                        val d = Labels.findDismiss(s.nodes)
                        if (d != null && now() - lastDismiss > 1500) {
                            lastDismiss = now()
                            AppLog.i("Gemini: закрываю окно «${d.text.ifEmpty { d.desc }}»")
                            UiTree.click(svc, d)
                        }
                        if (now() - t0 > 28_000) return fail("NO INPUT", "В Gemini не нашлось поля ввода (см. дамп экрана)")
                    } else if (sendTries > 0) {
                        val cur = if (input.hintShown) "" else input.text
                        if (cur.isEmpty() || !cur.contains(marker)) {
                            state = 1; sentAt = now(); stableSince = now()
                            baseCopies = Labels.copies(s.nodes).size
                            AppLog.i("Gemini: вопрос отправлен")
                            onSent()
                        } else if (now() - lastSend > 3500 && sendTries < 4) {
                            val send = Labels.findSend(s.nodes, input)
                            if (send != null && send.enabled) {
                                lastSend = now(); sendTries++
                                AppLog.i("Gemini: повторно нажимаю «Отправить»")
                                UiTree.click(svc, send)
                            }
                        } else if (sendTries >= 4 && now() - lastSend > 6000) {
                            return fail("NO SEND", "Не удалось нажать «Отправить» в Gemini (см. дамп экрана)")
                        }
                    } else {
                        val cur = if (input.hintShown) "" else input.text
                        if (!cur.contains(marker)) {
                            if (now() - lastSet > 1500) {
                                lastSet = now()
                                val ok = UiTree.setText(input, prompt)
                                AppLog.i("Gemini: вставляю вопрос (${if (ok) "ok" else "не вышло"})")
                            }
                        } else {
                            val send = Labels.findSend(s.nodes, input)
                            if (send != null && send.enabled && now() - lastSet > 600 && now() - windowSince > 3000) {   // 3 с: фото успевает прикрепиться
                                lastSend = now(); sendTries++
                                AppLog.i("Gemini: нажимаю «Отправить»")
                                UiTree.click(svc, send)
                            }
                        }
                        if (now() - t0 > 60_000 && sendTries == 0) return fail("NO SEND", "Не вышло вставить вопрос/нажать «Отправить»")
                    }
                } else {
                    val copies = Labels.copies(s.nodes)
                    val resp = Labels.responseText(s.nodes, marker, input)
                    val hash = resp.hashCode() * 31 + (if (stop != null) 1 else 0)
                    if (hash != lastHash) { lastHash = hash; stableSince = now() }
                    if (stop != null) sawStop = true
                    val stable = now() - stableSince
                    val newCopy = copies.size > baseCopies
                    val done = stop == null && (
                        (newCopy && stable >= 1500) ||
                            (resp.length >= 5 && sawStop && stable >= 5000) ||
                            (resp.length >= 5 && stable >= 10_000)
                        )
                    if (now() - lastReport > 15_000) { lastReport = now(); AppLog.i("Gemini думает… ${(now() - sentAt) / 1000} с") }
                    if (done) {
                        AppLog.i("Gemini: ответ готов (${if (newCopy) "есть «Копировать»" else "по тексту на экране"})")
                        var text: String? = null
                        if (newCopy) text = copyAnswer(ctx, svc, copies.maxByOrNull { it.r.top }!!)
                        if (text.isNullOrBlank()) {
                            if (newCopy) AppLog.i("буфер пуст — беру текст с экрана")
                            text = resp
                        }
                        return if (text.isBlank()) fail("EMPTY ANSWER", "Ответ Gemini не удалось прочитать (см. дамп экрана)")
                        else Result(text)
                    }
                }
            } finally {
                s.release()
            }
            if (!nap(350)) return fail("CANCELLED", "Остановлено")
        }
        return fail("TIMEOUT", "Gemini не ответил за ${OVERALL_MS / 1000} с")
    }

    /** Нажимает «Копировать» под ответом и читает буфер обмена. */
    private fun copyAnswer(ctx: Context, svc: AccessibilityService, copyBtn: UiNode): String? {
        val sentinel = "cdb-" + System.nanoTime()
        try {
            val cm = ctx.getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
            cm.setPrimaryClip(ClipData.newPlainText("cdb", sentinel))
        } catch (_: Throwable) {}
        UiTree.click(svc, copyBtn)
        if (!nap(600)) return null
        val got = ClipboardActivity.read(svc, ctx, 3500)
        return if (got == null || got == sentinel) null else got
    }

    /** Диагностика: дамп того, что служба видит в окне Gemini. */
    fun dumpScreen(): String {
        val svc = GeminiAccessibilityService.instance ?: return "Служба доступности выключена."
        val s = UiTree.snapshot(svc) ?: return "Окно Gemini сейчас не на экране (откройте Gemini и повторите)."
        return try { UiTree.dump(s) } finally { s.release() }
    }
}
