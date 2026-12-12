package com.pthk.remote

import android.os.Handler
import android.os.Looper
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import okio.ByteString
import okio.ByteString.Companion.toByteString
import java.io.ByteArrayOutputStream
import kotlin.random.Random

// A tiny MQTT 3.1.1 client over a WebSocket (QoS 0, clean session, one subscription), the same as
// the phone page's. It dials again by itself 3 s after the link drops. Callbacks run on the main thread.
class MqttWs(
    private val http: OkHttpClient,
    private val url: String,
    private val subTopic: String,
    private val onMessage: (topic: String, payload: ByteArray) -> Unit,
    private val onState: (up: Boolean) -> Unit,
) {
    private val main = Handler(Looper.getMainLooper())
    private var ws: WebSocket? = null
    private var buf = ByteArray(0)
    private var stopped = false
    private val waiting = ArrayList<ByteArray>()
    var up = false
        private set

    private val pinger = object : Runnable {
        override fun run() {
            ws?.send(byteArrayOf(0xC0.toByte(), 0).toByteString())
            main.postDelayed(this, 25_000)
        }
    }

    init {
        dial()
    }

    fun stop() {
        stopped = true
        main.removeCallbacksAndMessages(null)
        ws?.close(1000, null)
        ws = null
        setUp(false)
    }

    fun publish(topic: String, payload: ByteArray) {
        val p = packet(0x30, str(topic) + payload)
        if (up) ws?.send(p.toByteString()) else waiting.add(p)
    }

    private fun dial() {
        if (stopped) return
        buf = ByteArray(0)
        val req = Request.Builder().url(url).header("Sec-WebSocket-Protocol", "mqtt").build()
        ws = http.newWebSocket(req, object : WebSocketListener() {
            override fun onOpen(webSocket: WebSocket, response: Response) {
                val id = "pthka" + Random.nextLong().toULong().toString(36).take(10)
                val body = str("MQTT") + byteArrayOf(4, 2, 0, 60) + str(id)
                webSocket.send(packet(0x10, body).toByteString())
            }

            override fun onMessage(webSocket: WebSocket, bytes: ByteString) {
                main.post { if (webSocket == ws) { buf += bytes.toByteArray(); parse() } }
            }

            override fun onClosed(webSocket: WebSocket, code: Int, reason: String) = dropped(webSocket)
            override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) = dropped(webSocket)
        })
    }

    private fun dropped(socket: WebSocket) {
        main.post {
            if (socket != ws) return@post
            main.removeCallbacks(pinger)
            setUp(false)
            ws = null
            if (!stopped) main.postDelayed({ dial() }, 3000)
        }
    }

    private fun parse() {
        while (true) {
            val b = buf
            if (b.size < 2) return
            var len = 0
            var mul = 1
            var i = 1
            while (true) {
                if (i >= b.size || i > 4) return
                len += (b[i].toInt() and 127) * mul
                mul *= 128
                if (b[i].toInt() and 128 == 0) break
                i++
            }
            val start = i + 1
            if (b.size < start + len) return
            val h = b[0].toInt() and 0xff
            val body = b.copyOfRange(start, start + len)
            buf = b.copyOfRange(start + len, b.size)
            when (h shr 4) {
                2 -> if (body.size >= 2 && body[1].toInt() == 0)
                    ws?.send(packet(0x82, byteArrayOf(0, 1) + str(subTopic) + byteArrayOf(0)).toByteString())
                else ws?.close(1000, null)
                9 -> {
                    setUp(true)
                    main.removeCallbacks(pinger)
                    main.postDelayed(pinger, 25_000)
                }
                3 -> {
                    if (body.size < 2) continue
                    val tl = ((body[0].toInt() and 0xff) shl 8) or (body[1].toInt() and 0xff)
                    var at = 2 + tl
                    if ((h shr 1) and 3 != 0) at += 2
                    if (at > body.size) continue
                    onMessage(String(body, 2, tl), body.copyOfRange(at, body.size))
                }
            }
        }
    }

    private fun setUp(v: Boolean) {
        if (up == v) return
        up = v
        onState(v)
        if (v) {
            val q = ArrayList(waiting)
            waiting.clear()
            q.forEach { ws?.send(it.toByteString()) }
        }
    }

    private fun str(s: String): ByteArray {
        val b = s.toByteArray()
        return byteArrayOf((b.size shr 8).toByte(), (b.size and 255).toByte()) + b
    }

    private fun packet(h: Int, body: ByteArray): ByteArray {
        val out = ByteArrayOutputStream()
        out.write(h)
        var n = body.size
        do {
            var d = n % 128
            n /= 128
            if (n > 0) d = d or 128
            out.write(d)
        } while (n > 0)
        out.write(body)
        return out.toByteArray()
    }
}
