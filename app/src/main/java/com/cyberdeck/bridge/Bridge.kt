package com.cyberdeck.bridge

import android.content.Context
import android.graphics.Bitmap
import android.os.PowerManager
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.atomic.AtomicReference

/**
 * Главный цикл моста. Работает «от события»: дисплей после съёмки сам сообщает телефону о новом фото
 * (PushServer), и только тогда телефон:  скачивает фото с камеры (один GET /photo) -> «Скан» -> Gemini -> ответ на дисплей.
 * В простое никаких запросов к камере и дисплею нет (необязательный режим слежения выключен по умолчанию).
 */
object Bridge {
    enum class Phase(val ru: String) {
        OFF("Выключен"),
        IDLE("Жду фото: нажмите OK на дисплее"),
        DOWNLOAD("Скачиваю фото с камеры"),
        SCAN("Готовлю «Скан»"),
        GEMINI("Работаю с Gemini"),
        DELIVER("Отправляю ответ на дисплей"),
        DONE("Готово"),
        ERROR("Ошибка")
    }

    class Job(val src: String?, val cam: String, val id: Long, val size: Long, val ai: Boolean, val preset: Int)

    @Volatile var phase = Phase.OFF; private set
    @Volatile var detail = ""; private set
    @Volatile var phaseSince = System.currentTimeMillis(); private set
    @Volatile var camIp: String? = null; private set
    @Volatile var dispIp: String? = null; private set
    @Volatile var camPhoto = -1L; private set
    @Volatile var camRssi = 0; private set
    @Volatile var lastPushAt = 0L; private set
    @Volatile var camSeenAt = 0L; private set          // когда камера в последний раз сообщила свой адрес / прислали фото
    @Volatile var lastAnswer = ""; private set
    @Volatile var lastThumb: Bitmap? = null; private set
    @Volatile var lastPhotoId = 0L; private set
    @Volatile var lastError = ""; private set

    @Volatile private var running = false
    @Volatile private var retryReq = 0            // 1 = повторить последнее фото, 2 = заново отправить ответ на дисплей
    private var thread: Thread? = null
    private var cpuLock: PowerManager.WakeLock? = null
    private var push: PushServer? = null
    private var relay: Relay? = null
    private var lastJpeg: ByteArray? = null
    private var lastPreset = 0

    private val pending = AtomicReference<Job?>(null)
    private val wake = Object()

    // слежение за камерой (необязательно)
    private var pollBase = -1L
    private var pollUp = -1L
    private var pollFails = 0
    private var pollNext = 0L

    private val listeners = CopyOnWriteArrayList<() -> Unit>()
    fun addListener(l: () -> Unit) { listeners.addIfAbsent(l) }
    fun removeListener(l: () -> Unit) { listeners.remove(l) }
    private fun changed() { for (l in listeners) { try { l() } catch (_: Throwable) {} } }

    private fun now() = System.currentTimeMillis()

    private fun setPhase(p: Phase, d: String = "") {
        phase = p; detail = d; phaseSince = now()
        if (p == Phase.ERROR) lastError = d
        changed()
    }

    val isRunning: Boolean get() = running
    val receiverOk: Boolean get() = push?.listening == true
    val receiverError: String? get() = push?.error

    @Synchronized
    fun start(ctx: Context) {
        if (running && thread?.isAlive == true) return
        running = true
        try {
            val pm = ctx.applicationContext.getSystemService(Context.POWER_SERVICE) as PowerManager
            cpuLock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "cyberdeck:bridge").apply { setReferenceCounted(false); acquire() }
        } catch (_: Throwable) {}
        camIp = Cfg.camLast.ifEmpty { null }
        dispIp = Cfg.dispLast.ifEmpty { null }
        val ps = PushServer(
            { src, cam, id, size, ai, preset -> onPush(Job(src, cam, id, size, ai, preset)) },
            { _, ip -> onCamHello(ip) },
            { if (now() - camSeenAt < 180_000L) camIp else null },
            { changed() }
        )
        push = ps
        ps.start()
        relay = Relay { Cfg.camManual.ifEmpty { camIp ?: Cfg.camLast }.ifEmpty { null } }.also { it.start() }
        thread = Thread({ loop() }, "bridge").apply { isDaemon = true; start() }
        setPhase(Phase.IDLE)
        AppLog.i("мост запущен")
    }

    @Synchronized
    fun stop() {
        running = false
        GeminiDriver.cancel()
        push?.stop(); push = null
        relay?.stop(); relay = null
        synchronized(wake) { wake.notifyAll() }
        thread?.interrupt()
        thread = null
        try { cpuLock?.let { if (it.isHeld) it.release() } } catch (_: Throwable) {}
        cpuLock = null
        setPhase(Phase.OFF)
        AppLog.i("мост остановлен")
    }

    fun retryPhoto() { retryReq = 1; poke() }
    fun resendAnswer() { retryReq = 2; poke() }
    private fun poke() { synchronized(wake) { wake.notifyAll() } }

    private fun onCamHello(ip: String) {
        if (camIp != ip || now() - camSeenAt > 120_000L) AppLog.i("камера сообщила адрес: $ip")
        camIp = ip; camSeenAt = now()
        Cfg.camLast = ip
        changed()
    }

    private fun onPush(j: Job) {
        lastPushAt = now()
        camIp = j.cam; camSeenAt = now(); dispIp = j.src
        Cfg.camLast = j.cam
        if (!j.src.isNullOrEmpty()) Cfg.dispLast = j.src
        AppLog.i("дисплей сообщил о фото №${j.id} (камера ${j.cam})")
        pending.set(j)        // если телефон ещё занят прошлым фото, берётся самое новое
        poke()
        changed()
    }

    // ---------- цикл ----------
    private fun loop() {
        while (running) {
            try {
                val j = pending.getAndSet(null)
                if (j != null) { handleJob(j); continue }
                val req = retryReq
                if (req != 0) { retryReq = 0; handleRetry(req); continue }

                if ((phase == Phase.DONE || phase == Phase.ERROR) && now() - phaseSince > 10_000) setPhase(Phase.IDLE)
                if (Cfg.poll) pollOnce()

                synchronized(wake) {
                    if (pending.get() == null && retryReq == 0 && running) wake.wait(if (Cfg.poll) 2000L else 5000L)
                }
            } catch (e: InterruptedException) {
                break
            } catch (t: Throwable) {
                AppLog.i("сбой цикла: $t")
                try { Thread.sleep(2000) } catch (_: InterruptedException) { break }
            }
        }
    }

    private fun pollOnce() {
        if (now() < pollNext) return
        val cam = Cfg.camManual.ifEmpty { camIp ?: Cfg.camLast }
        if (cam.isEmpty()) { pollNext = now() + 10_000; return }
        val st = CamApi.camStatus(cam)
        if (st == null) {
            pollFails++
            pollNext = now() + minOf(5000L shl minOf(pollFails, 3), 40_000L)
            return
        }
        pollFails = 0; pollNext = now() + 5000
        camIp = cam; camPhoto = st.photo; camRssi = st.rssi
        if (pollUp >= 0 && st.uptime + 3 < pollUp) pollBase = 0       // камера перезагрузилась: счётчик фото сброшен
        pollUp = st.uptime
        if (pollBase < 0) { pollBase = st.photo; return }
        if (st.photo != pollBase) {
            pollBase = st.photo
            if (st.photo > 0 && Cfg.autoSend) {
                AppLog.i("слежение: новое фото №${st.photo}")
                pending.set(Job(null, cam, st.photo, st.size, false, 0))
            }
        }
    }

    private fun dispAddr(): String? = Cfg.dispManual.ifEmpty { dispIp ?: Cfg.dispLast.ifEmpty { null } }

    private fun handleRetry(req: Int) {
        if (req == 1) {
            val j = lastJpeg
            if (j != null) runPipeline(lastPhotoId, j, lastPreset)
            else setPhase(Phase.ERROR, "ещё нет снимка: сначала нажмите OK на дисплее")
        } else if (lastAnswer.isNotEmpty()) {
            deliver(lastAnswer, lastPreset)
        }
    }

    // ---------- обработка одного фото ----------
    private fun downloadPhoto(cam: String, id: Long, size: Long): ByteArray? {
        for (attempt in 1..3) {
            val r = Net.get("http://$cam/photo?id=$id", 2500, 15_000, 12 * 1024 * 1024)
            if (r != null) {
                if (r.code == 404) { AppLog.i("фото №$id уже заменено новым"); return null }
                if (r.code == 200 && PhotoPrep.isJpeg(r.body) && (size <= 0 || r.body.size.toLong() == size)) return r.body
                if (r.code == 200) AppLog.i("файл неполный (${r.body.size} из $size байт)")
            }
            AppLog.i("скачивание фото: попытка $attempt не удалась")
            try { Thread.sleep(800) } catch (_: InterruptedException) { return null }
        }
        return null
    }

    private fun handleJob(j: Job) {
        setPhase(Phase.DOWNLOAD, "фото №${j.id}")
        val jpeg = downloadPhoto(j.cam, j.id, j.size)
        if (jpeg == null) { fail("не удалось скачать фото №${j.id}", "NO PHOTO"); return }
        AppLog.i("фото №${j.id} скачано: ${jpeg.size / 1024} КБ")
        lastJpeg = jpeg; lastPhotoId = j.id
        val d = dispAddr()
        if (d != null) DisplayApi.stage(d, 5)           // камера свободна: дисплей может возобновить видео
        runPipeline(j.id, jpeg, if (j.ai) j.preset else Cfg.preset)
    }

    private fun fail(ru: String, code: String) {
        AppLog.i("ошибка: $ru")
        setPhase(Phase.ERROR, ru)
        dispAddr()?.let { DisplayApi.error(it, code) }
    }

    private fun runPipeline(id: Long, jpeg: ByteArray, preset: Int) {
        val ctx = BridgeApp.ctx
        lastPreset = preset
        setPhase(Phase.SCAN, if (Cfg.sendMode == 0) "режим «Скан»" else "оригинал")
        val prep = try { PhotoPrep.prepare(ctx, jpeg, id, Cfg.sendMode == 0) } catch (e: Throwable) {
            fail("фото не подготовлено: ${e.message}", "BAD PHOTO"); return
        }
        lastThumb = prep.thumb
        AppLog.i("для Gemini: ${if (prep.scanned) "скан" else "оригинал"} ${prep.width}x${prep.height}, ${prep.bytes / 1024} КБ")

        val prompt = Prompts.build(preset, Cfg.custom)
        setPhase(Phase.GEMINI, "режим ${Prompts.NAMES[preset]}")
        dispAddr()?.let { DisplayApi.stage(it, 6) }

        val res = GeminiDriver.ask(ctx, prep.file, prompt) {
            setPhase(Phase.GEMINI, "Gemini думает…")
            dispAddr()?.let { DisplayApi.stage(it, 7) }
        }
        if (!running) return
        val text = res.text
        if (text == null) { fail(res.ru, res.code); return }

        val answer = AnswerCleaner.clean(text)
        if (answer.isEmpty()) { fail("пустой ответ Gemini", "EMPTY ANSWER"); return }
        lastAnswer = answer
        AppLog.i("ответ Gemini: ${answer.length} символов")
        deliver(answer, preset)
    }

    private fun deliver(answer: String, preset: Int) {
        setPhase(Phase.DELIVER)
        val disp = dispAddr()
        if (disp == null) {
            setPhase(Phase.ERROR, "адрес дисплея неизвестен: нажмите OK на дисплее (ответ сохранён в приложении)")
            return
        }
        val err = DisplayApi.answer(disp, answer, preset)
        if (err == null) {
            AppLog.i("ответ показан на дисплее")
            setPhase(Phase.DONE, "ответ на дисплее")
        } else {
            AppLog.i("дисплей не принял ответ: $err")
            setPhase(Phase.ERROR, "дисплей: $err")
        }
    }
}
