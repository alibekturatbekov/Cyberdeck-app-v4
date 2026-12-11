package com.cyberdeck.bridge

import android.app.Application
import android.content.Context

class BridgeApp : Application() {
    override fun onCreate() {
        super.onCreate()
        ctx = applicationContext
    }

    companion object {
        lateinit var ctx: Context
            private set
    }
}
