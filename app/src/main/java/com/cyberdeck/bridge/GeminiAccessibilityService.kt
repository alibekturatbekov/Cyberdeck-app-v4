package com.cyberdeck.bridge

import android.accessibilityservice.AccessibilityService
import android.content.Intent
import android.view.accessibility.AccessibilityEvent

/**
 * Служба доступности. Сама ничего не делает: ждёт команд от GeminiDriver.
 * По конфигурации (accessibility_service_config.xml) она получает доступ только к окнам Gemini.
 */
class GeminiAccessibilityService : AccessibilityService() {
    override fun onServiceConnected() {
        super.onServiceConnected()
        instance = this
        AppLog.i("служба доступности подключена")
    }

    override fun onAccessibilityEvent(event: AccessibilityEvent?) {
        // события не нужны: интерфейс Gemini опрашивается по таймеру только во время работы с запросом
    }

    override fun onInterrupt() {}

    override fun onUnbind(intent: Intent?): Boolean {
        if (instance === this) instance = null
        AppLog.i("служба доступности отключена")
        return super.onUnbind(intent)
    }

    override fun onDestroy() {
        if (instance === this) instance = null
        super.onDestroy()
    }

    companion object {
        @Volatile var instance: GeminiAccessibilityService? = null
    }
}
