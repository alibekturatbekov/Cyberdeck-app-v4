package com.cyberdeck.bridge

import android.Manifest
import android.app.Activity
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.PowerManager
import android.provider.Settings
import android.text.Editable
import android.text.InputType
import android.text.TextWatcher
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.WindowManager
import android.widget.AdapterView
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.EditText
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.ScrollView
import android.widget.Spinner
import android.widget.Switch
import android.widget.TextView
import android.widget.Toast

private typealias Phase = Bridge.Phase

class MainActivity : Activity() {
    private val ui = Handler(Looper.getMainLooper())

    private val BG = Color.parseColor("#0B0F14")
    private val CARD = Color.parseColor("#141B24")
    private val ACC = Color.parseColor("#00E5A8")
    private val TXT = Color.parseColor("#E6EDF3")
    private val DIM = Color.parseColor("#8B98A5")
    private val BAD = Color.parseColor("#FF5A6A")
    private val WARN = Color.parseColor("#FFC04D")

    private lateinit var tvPhase: TextView
    private lateinit var tvDetail: TextView
    private lateinit var bar: ProgressBar
    private lateinit var btnRun: Button
    private lateinit var tvRecv: TextView
    private lateinit var tvCam: TextView
    private lateinit var tvDisp: TextView
    private lateinit var setupBox: LinearLayout
    private lateinit var imgThumb: ImageView
    private lateinit var tvAnswer: TextView
    private lateinit var tvLog: TextView

    private val listener: () -> Unit = { ui.post { refresh() } }
    private val tick = object : Runnable {
        override fun run() { refresh(); ui.postDelayed(this, 1000) }
    }

    private fun dp(v: Int) = (v * resources.displayMetrics.density + 0.5f).toInt()

    // ---------- построение интерфейса ----------
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val root = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setPadding(dp(14), dp(14), dp(14), dp(30)) }
        val scroll = ScrollView(this).apply { setBackgroundColor(BG); isFillViewport = true; addView(root) }
        setContentView(scroll)

        root.addView(text("CYBERDECK BRIDGE", 22, ACC, bold = true))
        root.addView(text("Камера → Gemini → дисплей, без API-ключей", 13, DIM).also { (it.layoutParams as LinearLayout.LayoutParams).bottomMargin = dp(10) })

        // --- состояние ---
        val st = card(root)
        tvPhase = text("", 20, TXT, bold = true); st.addView(tvPhase)
        tvDetail = text("", 14, DIM); st.addView(tvDetail)
        bar = ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal).apply { isIndeterminate = true; visibility = View.GONE }
        st.addView(bar, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(8)).apply { topMargin = dp(8) })
        btnRun = button("") { toggleRun() }
        st.addView(btnRun)

        // --- устройства ---
        val dv = card(root)
        dv.addView(text("СВЯЗЬ", 12, DIM, bold = true))
        tvRecv = text("", 15, TXT); dv.addView(tvRecv)
        tvCam = text("", 14, TXT); dv.addView(tvCam)
        tvDisp = text("", 14, TXT); dv.addView(tvDisp)
        dv.addView(text("Приложение ничего не опрашивает и не сканирует сеть: дисплей сам сообщает телефону о новом фото.", 12, DIM))

        // --- настройка ---
        val sc = card(root)
        sc.addView(text("ПОДГОТОВКА (один раз)", 12, DIM, bold = true))
        setupBox = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        sc.addView(setupBox)

        // --- последний результат ---
        val lr = card(root)
        lr.addView(text("ПОСЛЕДНИЙ РЕЗУЛЬТАТ", 12, DIM, bold = true))
        imgThumb = ImageView(this).apply { adjustViewBounds = true; maxHeight = dp(180); scaleType = ImageView.ScaleType.FIT_START; visibility = View.GONE }
        lr.addView(imgThumb, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply { topMargin = dp(6) })
        tvAnswer = text("пока нет", 14, TXT).apply { setTextIsSelectable(true) }
        lr.addView(tvAnswer)
        val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        row.addView(button("Спросить Gemini снова") { Bridge.retryPhoto(); toast("Повтор запущен") }, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        row.addView(button("Ответ на дисплей") { Bridge.resendAnswer(); toast("Отправляю") }, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        lr.addView(row)

        // --- параметры ---
        val pr = card(root)
        pr.addView(text("ПАРАМЕТРЫ", 12, DIM, bold = true))
        val sw = Switch(this).apply {
            text = "Отправлять каждое новое фото автоматически"; setTextColor(TXT); isChecked = Cfg.autoSend
            setOnCheckedChangeListener { _, c -> Cfg.autoSend = c }
        }
        pr.addView(sw)
        pr.addView(text("Что отправлять в Gemini", 13, DIM))
        val sm = Spinner(this)
        sm.adapter = ArrayAdapter(this, android.R.layout.simple_spinner_dropdown_item, arrayOf("Скан (как на веб-странице камеры)", "Оригинал с камеры"))
        sm.setSelection(Cfg.sendMode)
        sm.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
            override fun onItemSelected(p: AdapterView<*>?, v: View?, pos: Int, id: Long) { Cfg.sendMode = pos }
            override fun onNothingSelected(p: AdapterView<*>?) {}
        }
        pr.addView(sm)
        pr.addView(text("Режим по умолчанию — «Решить» (решение задач, как студент на листочке). Применяется, если фото снято не в приложении AI на дисплее", 13, DIM))
        val sp = Spinner(this)
        sp.adapter = ArrayAdapter(this, android.R.layout.simple_spinner_dropdown_item, Prompts.NAMES_RU)
        sp.setSelection(Cfg.preset)
        sp.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
            override fun onItemSelected(p: AdapterView<*>?, v: View?, pos: Int, id: Long) { Cfg.preset = pos }
            override fun onNothingSelected(p: AdapterView<*>?) {}
        }
        pr.addView(sp)
        pr.addView(field("Свой вопрос (режим «Свой вопрос»)", Cfg.custom, false) { Cfg.custom = it })
        pr.addView(field("PIN веб-пульта дисплея (WEB_PIN в прошивке)", Cfg.pin, false) { Cfg.pin = it.ifEmpty { "1234" } })
        val sp2 = Switch(this).apply {
            text = "Дополнительно следить за камерой раз в 5 с (для фото, снятых не кнопкой дисплея, например с веб-страницы)"
            setTextColor(TXT); isChecked = Cfg.poll
            setOnCheckedChangeListener { _, c -> Cfg.poll = c }
        }
        pr.addView(sp2)
        pr.addView(text("Адреса нужны только для слежения; обычно запоминаются сами после первого снимка:", 13, DIM))
        pr.addView(field("IP камеры (необязательно)", Cfg.camManual, true) { Cfg.camManual = it })
        pr.addView(field("IP дисплея (необязательно)", Cfg.dispManual, true) { Cfg.dispManual = it })

        // --- диагностика ---
        val dg = card(root)
        dg.addView(text("ДИАГНОСТИКА", 12, DIM, bold = true))
        val r2 = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        r2.addView(button("Дамп экрана Gemini") { dumpGemini() }, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        r2.addView(button("Копировать журнал") { copyLog() }, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        dg.addView(r2)
        tvLog = text("", 11, DIM).apply { typeface = Typeface.MONOSPACE; setTextIsSelectable(true) }
        dg.addView(tvLog)
    }

    private fun card(parent: LinearLayout): LinearLayout {
        val c = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(14), dp(12), dp(14), dp(12))
            background = GradientDrawable().apply { setColor(CARD); cornerRadius = dp(12).toFloat() }
        }
        parent.addView(c, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply { bottomMargin = dp(10) })
        return c
    }

    private fun text(s: String, sp: Int, color: Int, bold: Boolean = false): TextView = TextView(this).apply {
        text = s; textSize = sp.toFloat(); setTextColor(color)
        if (bold) typeface = Typeface.DEFAULT_BOLD
        layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply { topMargin = dp(3) }
    }

    private fun button(label: String, onClick: () -> Unit): Button = Button(this).apply {
        text = label; isAllCaps = false; setTextColor(Color.BLACK)
        background = GradientDrawable().apply { setColor(ACC); cornerRadius = dp(10).toFloat() }
        setOnClickListener { onClick() }
        layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply { topMargin = dp(8); marginEnd = dp(4) }
    }

    private fun field(hint: String, value: String, ip: Boolean, onChange: (String) -> Unit): EditText = EditText(this).apply {
        setHint(hint); setText(value); setTextColor(TXT); setHintTextColor(DIM); textSize = 14f
        inputType = if (ip) InputType.TYPE_CLASS_PHONE else InputType.TYPE_CLASS_TEXT
        addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, a: Int, b: Int, c: Int) {}
            override fun onTextChanged(s: CharSequence?, a: Int, b: Int, c: Int) {}
            override fun afterTextChanged(s: Editable?) { onChange(s?.toString()?.trim() ?: "") }
        })
    }

    private fun toast(s: String) = Toast.makeText(this, s, Toast.LENGTH_SHORT).show()

    // ---------- жизненный цикл ----------
    override fun onStart() {
        super.onStart()
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)   // пока приложение на экране — не гасим
        Bridge.addListener(listener)
        ui.post(tick)
        if (Cfg.wantRun && !Bridge.isRunning) startBridge()
    }

    override fun onStop() {
        Bridge.removeListener(listener)
        ui.removeCallbacks(tick)
        window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        super.onStop()
    }

    // ---------- действия ----------
    private fun startBridge() {
        if (Build.VERSION.SDK_INT >= 33 && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), 11)
        }
        try {
            startForegroundService(Intent(this, BridgeService::class.java))
        } catch (e: Throwable) {
            AppLog.i("не удалось запустить службу: $e")
            toast("Не удалось запустить: ${e.javaClass.simpleName}")
        }
    }

    private fun toggleRun() {
        if (Bridge.isRunning) {
            startService(Intent(this, BridgeService::class.java).setAction(BridgeService.ACTION_STOP))
        } else {
            startBridge()
        }
    }

    private fun dumpGemini() {
        toast("Откройте Gemini — дамп через 6 секунд")
        Thread({
            try { Thread.sleep(6000) } catch (_: InterruptedException) {}
            val d = GeminiDriver.dumpScreen()
            AppLog.dump = d
            AppLog.i("дамп экрана Gemini снят (${d.lines().size} строк), нажмите «Копировать журнал»")
            ui.post { refresh() }
        }, "dump").start()
    }

    private fun copyLog() {
        val s = AppLog.text(250) + if (AppLog.dump.isNotEmpty()) "\n\n--- ДАМП ЭКРАНА GEMINI ---\n" + AppLog.dump else ""
        try {
            (getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager).setPrimaryClip(ClipData.newPlainText("cdb", s))
            toast("Журнал скопирован")
        } catch (_: Throwable) { toast("Не удалось скопировать") }
    }

    private fun a11yEnabled(): Boolean {
        if (GeminiAccessibilityService.instance != null) return true
        val s = Settings.Secure.getString(contentResolver, Settings.Secure.ENABLED_ACCESSIBILITY_SERVICES) ?: return false
        return s.contains(packageName + "/") && s.contains("GeminiAccessibilityService")
    }

    private fun geminiInstalled(): Boolean = UiTree.PKGS.any {
        try { packageManager.getPackageInfo(it, 0); true } catch (_: Exception) { false }
    }

    private fun batteryOk(): Boolean = try {
        (getSystemService(Context.POWER_SERVICE) as PowerManager).isIgnoringBatteryOptimizations(packageName)
    } catch (_: Throwable) { true }

    private fun notifOk(): Boolean = Build.VERSION.SDK_INT < 33 ||
        checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED

    private fun open(i: Intent) { try { startActivity(i) } catch (_: Throwable) { toast("Не удалось открыть настройки") } }

    // ---------- обновление экрана ----------
    private fun refresh() {
        val p = Bridge.phase
        tvPhase.text = p.ru
        val secs = (System.currentTimeMillis() - Bridge.phaseSince) / 1000
        tvDetail.text = when {
            p == Phase.OFF -> "Нажмите «Запустить»"
            Bridge.detail.isNotEmpty() && (p == Phase.GEMINI || p == Phase.DOWNLOAD) -> "${Bridge.detail} · ${secs} с"
            Bridge.detail.isNotEmpty() -> Bridge.detail
            else -> ""
        }
        tvPhase.setTextColor(if (p == Phase.ERROR) BAD else if (p == Phase.DONE) ACC else TXT)
        bar.visibility = if (p == Phase.DOWNLOAD || p == Phase.GEMINI || p == Phase.DELIVER) View.VISIBLE else View.GONE
        btnRun.text = if (Bridge.isRunning) "Остановить мост" else "Запустить мост"

        tvRecv.text = when {
            !Bridge.isRunning -> "○ Приёмник выключен"
            Bridge.receiverOk -> "● Приёмник слушает порт ${PushServer.PORT}"
            else -> "✗ Приёмник: ${Bridge.receiverError ?: "запускается…"}"
        }
        tvRecv.setTextColor(if (!Bridge.isRunning) DIM else if (Bridge.receiverOk) ACC else BAD)
        val cam = Bridge.camIp ?: Cfg.camLast.ifEmpty { null }
        val disp = Bridge.dispIp ?: Cfg.dispLast.ifEmpty { null }
        val ago = if (Bridge.lastPushAt > 0) " · последнее фото ${(System.currentTimeMillis() - Bridge.lastPushAt) / 1000} с назад" else ""
        tvCam.text = if (cam != null) "Камера: $cam" + (if (Bridge.camPhoto >= 0) " · фото №${Bridge.camPhoto}" else "") else "Камера: адрес появится после первого снимка"
        tvDisp.text = (if (disp != null) "Дисплей: $disp" else "Дисплей: адрес появится после первого снимка") + ago

        buildSetup()

        val th = Bridge.lastThumb
        if (th != null) { imgThumb.setImageBitmap(th); imgThumb.visibility = View.VISIBLE }
        tvAnswer.text = if (Bridge.lastAnswer.isEmpty()) "пока нет" else Bridge.lastAnswer
        tvLog.text = AppLog.text(40)
    }

    private fun buildSetup() {
        setupBox.removeAllViews()
        fun row(ok: Boolean, label: String, action: String?, onClick: (() -> Unit)?) {
            setupBox.addView(text((if (ok) "✓ " else "✗ ") + label, 14, if (ok) ACC else WARN))
            if (!ok && action != null && onClick != null) setupBox.addView(button(action) { onClick() })
        }
        row(a11yEnabled(), "Служба доступности включена", "Открыть настройки доступности") {
            open(Intent(Settings.ACTION_ACCESSIBILITY_SETTINGS))
        }
        row(geminiInstalled(), "Приложение Gemini установлено", null, null)
        row(notifOk(), "Разрешены уведомления", "Разрешить") {
            if (Build.VERSION.SDK_INT >= 33) requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), 11)
        }
        row(batteryOk(), "Без ограничений по батарее (чтобы мост не засыпал)", "Снять ограничение") {
            open(Intent(Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS, Uri.parse("package:$packageName")))
        }
        setupBox.addView(text("Точку доступа включите вручную: SSID и пароль те же, что в скетчах (Alibek / 84018401).", 12, DIM))
        setupBox.addView(button("Открыть настройки точки доступа") {
            try { startActivity(Intent("android.settings.TETHER_SETTINGS")) }
            catch (_: Throwable) { open(Intent(Settings.ACTION_WIRELESS_SETTINGS)) }
        })
    }

}
