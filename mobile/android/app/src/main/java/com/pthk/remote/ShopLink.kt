package com.pthk.remote

import android.net.Uri
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeout
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import org.json.JSONObject
import java.net.URLEncoder
import java.util.concurrent.TimeUnit

// Where a shop is. Over the internet: the room key (+ the owner's admin key) from the online QR code.
// On the shop's Wi-Fi: the program's address and token (a new token each time the program starts).
data class ShopAddr(
    val room: String = "",
    val admin: String = "",
    val broker: String = DEFAULT_BROKER,
    val httpBase: String = "",
    val httpKey: String = "",
) {
    val online get() = room.isNotEmpty()
    val owner get() = if (online) admin.isNotEmpty() else false
    val id get() = if (online) "r:$room" else "w:$httpBase"

    fun toJson(): JSONObject = JSONObject().put("r", room).put("a", admin).put("b", broker)
        .put("h", httpBase).put("k", httpKey)

    companion object {
        const val DEFAULT_BROKER = "wss://broker.emqx.io:8084/mqtt"
        private val keyRx = Regex("^[A-Za-z0-9_-]{8,64}$")

        fun fromJson(o: JSONObject) = ShopAddr(
            o.optString("r"), o.optString("a"), o.optString("b").ifEmpty { DEFAULT_BROKER },
            o.optString("h"), o.optString("k"),
        )

        // a scanned QR code, a pasted link or a typed room key; null when it is none of them
        fun parse(text: String): ShopAddr? {
            val t = text.trim()
            if (keyRx.matches(t)) return ShopAddr(room = t)
            val hash = t.indexOf('#')
            if (hash >= 0) {
                val p = Uri.parse("x://x/?" + t.substring(hash + 1))
                val r = p.getQueryParameter("r") ?: return null
                if (!keyRx.matches(r)) return null
                val a = p.getQueryParameter("a").orEmpty().takeIf { keyRx.matches(it) }.orEmpty()
                val b = p.getQueryParameter("b").orEmpty()
                return ShopAddr(room = r, admin = a,
                    broker = if (b.startsWith("wss://") || b.startsWith("ws://")) b else DEFAULT_BROKER)
            }
            val u = Uri.parse(t)
            val k = u.getQueryParameter("k")
            if (u.scheme == "http" && !u.host.isNullOrEmpty() && !k.isNullOrEmpty())
                return ShopAddr(httpBase = "http://${u.host}:${if (u.port > 0) u.port else 80}", httpKey = k)
            return null
        }
    }
}

class ShopLink(val addr: ShopAddr, private val phoneId: String, private val onUp: (Boolean) -> Unit) {
    private val http = OkHttpClient.Builder()
        .connectTimeout(10, TimeUnit.SECONDS)
        .readTimeout(35, TimeUnit.SECONDS)
        .build()
    private var mq: MqttWs? = null
    private val topic = if (addr.online) RoomCrypto.topicFor(addr.room) else ""
    private val aesKey = if (addr.online) RoomCrypto.aesKeyFor(addr.room) else ByteArray(0)
    private val waits = HashMap<Long, CompletableDeferred<JSONObject>>()
    private var seq = 0L

    init {
        if (addr.online) {
            mq = MqttWs(http, addr.broker, "$topic/d/$phoneId", ::onDown, onUp)
        }
    }

    val up get() = mq?.up ?: true

    fun close() {
        mq?.stop()
        mq = null
        synchronized(waits) { waits.values.forEach { it.cancel() }; waits.clear() }
    }

    // The program's API (SongRequestServer::api). Throws when the shop does not answer.
    suspend fun call(path: String, args: List<Pair<String, String>> = emptyList()): JSONObject {
        val qs = args.joinToString("&") { enc(it.first) + "=" + enc(it.second) }
        val wait = if (path == "search") 30_000L else 9_000L
        return if (addr.online) mqCall("/api/$path", qs, wait) else httpCall("/api/$path", qs)
    }

    private suspend fun mqCall(path: String, qs: String, wait: Long): JSONObject {
        val link = mq ?: error("closed")
        val n: Long
        val done = CompletableDeferred<JSONObject>()
        synchronized(waits) {
            n = maxOf(System.currentTimeMillis(), seq + 1)
            seq = n
            waits[n] = done
        }
        val m = JSONObject().put("c", phoneId).put("n", n).put("p", path).put("q", qs)
        if (addr.admin.isNotEmpty())
            m.put("s", RoomCrypto.signHex(addr.admin, "$phoneId|$n|$path|$qs"))
        val sealed = RoomCrypto.seal(aesKey, m.toString().toByteArray())
        withContext(Dispatchers.Main) { link.publish("$topic/u", sealed) }
        try {
            return withTimeout(wait) { done.await() }
        } finally {
            synchronized(waits) { waits.remove(n) }
        }
    }

    private fun onDown(t: String, payload: ByteArray) {
        val plain = RoomCrypto.open(aesKey, payload) ?: return
        val o = try { JSONObject(String(plain)) } catch (e: Exception) { return }
        val n = o.optLong("n")
        val r = o.optJSONObject("r") ?: JSONObject()
        synchronized(waits) { waits.remove(n) }?.complete(r)
    }

    private suspend fun httpCall(path: String, qs: String): JSONObject = withContext(Dispatchers.IO) {
        val req = Request.Builder()
            .url(addr.httpBase + path + "?k=" + enc(addr.httpKey))
            .post(qs.toRequestBody("application/x-www-form-urlencoded".toMediaType()))
            .build()
        http.newCall(req).execute().use { r ->
            if (!r.isSuccessful) error("http ${r.code}")
            JSONObject(r.body?.string().orEmpty())
        }
    }

    private fun enc(s: String) = URLEncoder.encode(s, "UTF-8")
}
