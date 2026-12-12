package com.pthk.remote

import android.app.Application
import androidx.lifecycle.DefaultLifecycleObserver
import androidx.lifecycle.LifecycleOwner
import androidx.lifecycle.ProcessLifecycleOwner

class PthkApp : Application() {
    override fun onCreate() {
        super.onCreate()
        Shop.init(this)
        ProcessLifecycleOwner.get().lifecycle.addObserver(object : DefaultLifecycleObserver {
            override fun onStart(owner: LifecycleOwner) {
                Shop.uiVisible = true
                Shop.refresh()
            }

            override fun onStop(owner: LifecycleOwner) {
                Shop.uiVisible = false
            }
        })
    }
}
