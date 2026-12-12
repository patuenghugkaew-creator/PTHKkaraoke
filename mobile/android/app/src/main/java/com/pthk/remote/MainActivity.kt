package com.pthk.remote

import android.Manifest
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import android.widget.Toast
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.core.content.ContextCompat
import com.journeyapps.barcodescanner.ScanContract
import com.journeyapps.barcodescanner.ScanOptions

class MainActivity : ComponentActivity() {
    private val scanner = registerForActivityResult(ScanContract()) { r ->
        r.contents?.let { openText(it) }
    }
    private val askNotify = registerForActivityResult(ActivityResultContracts.RequestPermission()) {}

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        Shop.init(this)
        handleLink(intent)
        setContent {
            PthkTheme {
                AppScreen(onScan = ::scan, onOpenText = ::openText, onAskNotify = ::askNotifyOnce,
                    onScreen = { startActivity(Intent(this, ScreenActivity::class.java).putExtra("url", it)) })
            }
        }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        handleLink(intent)
    }

    // the program's link opened with this app (from the camera app or a chat)
    private fun handleLink(i: Intent?) {
        val d = i?.dataString ?: return
        if (i.action == Intent.ACTION_VIEW) openText(d)
    }

    private fun scan() {
        scanner.launch(ScanOptions()
            .setDesiredBarcodeFormats(ScanOptions.QR_CODE)
            .setPrompt("ส่องกล้องไปที่ QR บนจอคาราโอเกะ")
            .setBeepEnabled(false)
            .setOrientationLocked(false))
    }

    fun openText(text: String): Boolean {
        val a = ShopAddr.parse(text)
        if (a == null) {
            Toast.makeText(this, "QR / ลิงก์นี้ไม่ใช่ของระบบขอเพลง PTHK", Toast.LENGTH_LONG).show()
            return false
        }
        Shop.open(a)
        if (!a.online)
            Toast.makeText(this, "ต่อผ่าน Wi-Fi: ถ้าเปิดโปรแกรมใหม่ ต้องสแกนใหม่", Toast.LENGTH_LONG).show()
        return true
    }

    private fun askNotifyOnce() {
        if (Build.VERSION.SDK_INT >= 33 &&
            ContextCompat.checkSelfPermission(this, Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
            val p = getSharedPreferences("pthk", MODE_PRIVATE)
            if (!p.getBoolean("askedNotify", false)) {
                p.edit().putBoolean("askedNotify", true).apply()
                askNotify.launch(Manifest.permission.POST_NOTIFICATIONS)
            }
        }
    }
}
