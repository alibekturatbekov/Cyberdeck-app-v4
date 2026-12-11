package com.cyberdeck.bridge

import android.accessibilityservice.AccessibilityService
import android.accessibilityservice.GestureDescription
import android.graphics.Path
import android.graphics.Rect
import android.os.Build
import android.os.Bundle
import android.view.accessibility.AccessibilityNodeInfo

/** Снимок одного узла интерфейса. */
class UiNode(val info: AccessibilityNodeInfo) {
    val text: String = info.text?.toString() ?: ""
    val desc: String = info.contentDescription?.toString() ?: ""
    val cls: String = info.className?.toString() ?: ""
    val id: String = info.viewIdResourceName ?: ""
    val r = Rect()
    val enabled: Boolean = info.isEnabled
    val editable: Boolean = info.isEditable || cls.endsWith("EditText")
    val visible: Boolean = info.isVisibleToUser
    val hintShown: Boolean = Build.VERSION.SDK_INT >= 26 && info.isShowingHintText
    val canClick: Boolean = info.isClickable || info.actionList.any { it.id == AccessibilityNodeInfo.ACTION_CLICK }

    init { info.getBoundsInScreen(r) }

    fun label(): String = (desc + " | " + text).lowercase()
}

/** Снимок окна Gemini. release() обязателен после использования. */
class Snap(val nodes: List<UiNode>) {
    fun release() {
        if (Build.VERSION.SDK_INT >= 33) return   // с Android 13 recycle() ничего не делает
        for (n in nodes) {
            try { @Suppress("DEPRECATION") n.info.recycle() } catch (_: Throwable) {}
        }
    }
}

object UiTree {
    val PKGS = arrayOf("com.google.android.apps.bard", "com.google.android.googlequicksearchbox")

    private fun isGemini(n: AccessibilityNodeInfo?): Boolean {
        val p = n?.packageName?.toString() ?: return false
        return PKGS.contains(p)
    }

    private fun findRoot(svc: AccessibilityService): AccessibilityNodeInfo? {
        try {
            val a = svc.rootInActiveWindow
            if (isGemini(a)) return a
            if (a != null && Build.VERSION.SDK_INT < 33) { @Suppress("DEPRECATION") a.recycle() }
        } catch (_: Throwable) {}
        try {
            for (w in svc.windows) {
                val r = w.root ?: continue
                if (isGemini(r)) return r
                if (Build.VERSION.SDK_INT < 33) { @Suppress("DEPRECATION") r.recycle() }
            }
        } catch (_: Throwable) {}
        return null
    }

    private fun walk(n: AccessibilityNodeInfo, out: ArrayList<UiNode>, depth: Int) {
        if (out.size >= 1500 || depth > 45) return
        out.add(UiNode(n))
        val cnt = n.childCount
        for (i in 0 until cnt) {
            val c = try { n.getChild(i) } catch (_: Throwable) { null } ?: continue
            walk(c, out, depth + 1)
        }
    }

    /** Текущее окно Gemini или null, если Gemini сейчас не на экране. */
    fun snapshot(svc: AccessibilityService): Snap? {
        val root = findRoot(svc) ?: return null
        val list = ArrayList<UiNode>()
        try { walk(root, list, 0) } catch (_: Throwable) {}
        return Snap(list)
    }

    fun click(svc: AccessibilityService, n: UiNode): Boolean {
        try {
            if (n.info.isEnabled && n.info.performAction(AccessibilityNodeInfo.ACTION_CLICK)) return true
            var p: AccessibilityNodeInfo? = n.info.parent
            var d = 0
            while (p != null && d < 4) {
                if (p.isClickable && p.isEnabled && p.performAction(AccessibilityNodeInfo.ACTION_CLICK)) return true
                p = p.parent
                d++
            }
        } catch (_: Throwable) {}
        return tap(svc, n.r.centerX(), n.r.centerY())
    }

    fun tap(svc: AccessibilityService, x: Int, y: Int): Boolean {
        return try {
            val path = Path().apply { moveTo(x.toFloat(), y.toFloat()) }
            val g = GestureDescription.Builder()
                .addStroke(GestureDescription.StrokeDescription(path, 0, 60))
                .build()
            svc.dispatchGesture(g, null, null)
        } catch (_: Throwable) { false }
    }

    fun setText(n: UiNode, s: String): Boolean {
        return try {
            n.info.performAction(AccessibilityNodeInfo.ACTION_FOCUS)
            val b = Bundle()
            b.putCharSequence(AccessibilityNodeInfo.ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE, s)
            n.info.performAction(AccessibilityNodeInfo.ACTION_SET_TEXT, b)
        } catch (_: Throwable) { false }
    }

    /** Текстовый дамп окна — для диагностики (кнопка «Дамп экрана Gemini»). */
    fun dump(s: Snap): String {
        val sb = StringBuilder()
        for (n in s.nodes) {
            if (n.text.isEmpty() && n.desc.isEmpty() && !n.canClick && !n.editable) continue
            sb.append(n.cls.substringAfterLast('.')).append(" [").append(n.r.left).append(',').append(n.r.top)
                .append(',').append(n.r.right).append(',').append(n.r.bottom).append("]")
            if (n.id.isNotEmpty()) sb.append(" id=").append(n.id.substringAfterLast('/'))
            if (n.text.isNotEmpty()) sb.append(" text=\"").append(n.text.take(80).replace('\n', ' ')).append('"')
            if (n.desc.isNotEmpty()) sb.append(" desc=\"").append(n.desc.take(80).replace('\n', ' ')).append('"')
            if (n.canClick) sb.append(" CLICK")
            if (n.editable) sb.append(" EDIT")
            if (!n.enabled) sb.append(" disabled")
            if (!n.visible) sb.append(" hidden")
            sb.append('\n')
        }
        return sb.toString()
    }
}

/** Как приложение Gemini подписывает свои кнопки (русский, английский, турецкий, кыргызский, украинский). */
object Labels {
    private val SEND = arrayOf("send", "отправ", "надіслат", "gönder", "жөнөт", "жиберу", "жіберу")
    private val SEND_BAD = arrayOf("feedback", "отзыв", "geri bildirim", "відгук", "пожаловат", "report", "сообщить")
    private val STOP = arrayOf("stop", "останов", "стоп", "зупин", "durdur", "токтот")
    private val COPY = setOf(
        "copy", "copy response", "copy text", "copy message",
        "копировать", "скопировать", "копировать ответ", "скопировать ответ", "копировать текст",
        "kopyala", "yanıtı kopyala", "көчүрүү", "копіювати", "скопіювати"
    )
    private val DISMISS = setOf(
        "not now", "skip", "no thanks", "got it", "не сейчас", "пропустить", "нет, спасибо", "понятно",
        "şimdi değil", "atla", "anladım", "не зараз", "пропустити"
    )

    private fun has(s: String, keys: Array<String>) = keys.any { s.contains(it) }

    fun pickInput(nodes: List<UiNode>): UiNode? =
        nodes.filter { it.editable && it.visible }.maxByOrNull { it.r.top }

    fun findSend(nodes: List<UiNode>, input: UiNode?): UiNode? {
        val c = nodes.filter { n ->
            n.visible && !n.editable && n.canClick &&
                (has(n.desc.lowercase(), SEND) || (n.text.length < 24 && has(n.text.lowercase(), SEND))) &&
                !has(n.label(), SEND_BAD)
        }
        if (c.isNotEmpty()) return c.maxByOrNull { it.r.top }
        // запасной путь: кнопка правее поля ввода в той же строке
        if (input != null) {
            return nodes.filter { n ->
                n.visible && n.canClick && n.enabled && n !== input && !n.editable &&
                    n.r.centerX() > input.r.centerX() &&
                    Math.abs(n.r.centerY() - input.r.centerY()) <= maxOf(input.r.height(), 110)
            }.maxByOrNull { it.r.right }
        }
        return null
    }

    fun findStop(nodes: List<UiNode>): UiNode? = nodes.firstOrNull { n ->
        n.visible && n.canClick && !n.editable &&
            (has(n.desc.lowercase(), STOP) || (n.text.length < 24 && has(n.text.lowercase(), STOP)))
    }

    fun copies(nodes: List<UiNode>): List<UiNode> = nodes.filter { n ->
        n.canClick && !n.editable &&
            (COPY.contains(n.desc.trim().lowercase()) || (n.text.length < 24 && COPY.contains(n.text.trim().lowercase())))
    }

    fun findDismiss(nodes: List<UiNode>): UiNode? = nodes.firstOrNull { n ->
        n.visible && n.canClick &&
            (DISMISS.contains(n.text.trim().lowercase()) || DISMISS.contains(n.desc.trim().lowercase()))
    }

    private fun chrome(t: String): Boolean {
        val l = t.lowercase().trim()
        if (l == "gemini") return true
        if (l.contains("gemini") && (l.contains("ошиб") || l.contains("mistake") || l.contains("hata"))) return true
        return false
    }

    /** Запасной способ достать ответ: весь текст ниже сообщения пользователя и выше поля ввода. */
    fun responseText(nodes: List<UiNode>, marker: String, input: UiNode?): String {
        val anchor = nodes.filter { it.visible && !it.editable && it.text.contains(marker) }.maxByOrNull { it.r.top }
        val top = anchor?.r?.bottom ?: 0
        val limit = input?.r?.top ?: Int.MAX_VALUE
        val parts = nodes.filter { n ->
            n.visible && !n.editable && n !== anchor && n.text.trim().length >= 2 &&
                !n.text.contains(marker) && n.r.top >= top - 2 && n.r.bottom <= limit + 4 && !chrome(n.text)
        }.sortedWith(compareBy({ it.r.top }, { it.r.left }))
        val out = ArrayList<String>()
        for (p in parts) {
            val t = p.text.trim()
            if (out.isEmpty() || out.last() != t) out.add(t)
        }
        return out.joinToString("\n")
    }
}
