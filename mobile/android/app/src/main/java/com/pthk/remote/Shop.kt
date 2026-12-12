package com.pthk.remote

import android.Manifest
import android.annotation.SuppressLint
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.core.app.NotificationCompat
import androidx.core.app.NotificationManagerCompat
import androidx.core.content.ContextCompat
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import org.json.JSONArray
import org.json.JSONObject

data class Song(val title: String, val artist: String)
data class Req(val id: Int, val title: String, val artist: String, val who: String, val status: String)
data class ShopState(
    val now: Song?,
    val queue: List<Song>,
    val mine: List<Req>,
    val pending: List<Req>,
    val owner: Boolean,
    val auto: Boolean,
    val cheerEmoji: Boolean,
    val cheerSound: Boolean,
    val emojis: List<String>,
    val sounds: List<Pair<String, String>>,
    val ctl: Ctl?,
)
// the program's playback, for the owner's phone (SongRequestServer::control)
data class Ctl(
    val playing: Boolean, val paused: Boolean, val vol: Int, val volMax: Int, val muted: Boolean,
    val key: Int, val midi: Boolean, val bpm: Int, val tempo: Int, val vocalOff: Boolean, val drumHold: Boolean,
    val songDb: Double, val pads: List<String>?, val bank: String,
)
data class SavedShop(val addr: ShopAddr, val name: String, val last: Long)

enum class Net { Connecting, Up, NoShop }

// The app's one link to the shop, shared by the screens and the background watch (WatchService).
@SuppressLint("StaticFieldLeak")
object Shop {
    private lateinit var app: Context
    private val prefs by lazy { app.getSharedPreferences("pthk", Context.MODE_PRIVATE) }
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main)
    lateinit var phoneId: String
        private set

    var who by mutableStateOf("")
        private set
    var shops by mutableStateOf(listOf<SavedShop>())
    var current by mutableStateOf<SavedShop?>(null)
    var state by mutableStateOf<ShopState?>(null)
    var net by mutableStateOf(Net.Connecting)
    var uiVisible = false

    private var link: ShopLink? = null
    private var poller: Job? = null
    private val lastStatus = HashMap<Int, String>()
    private val told = HashSet<String>()

    fun init(ctx: Context) {
        if (::app.isInitialized) return
        app = ctx.applicationContext
        phoneId = prefs.getString("phoneId", null)?.takeIf { Regex("^[A-Za-z0-9]{6,40}$").matches(it) }
            ?: RoomCrypto.newPhoneId().also { prefs.edit().putString("phoneId", it).apply() }
        who = prefs.getString("who", "").orEmpty()
        shops = try {
            val a = JSONArray(prefs.getString("shops", "[]"))
            (0 until a.length()).map { a.getJSONObject(it) }.map {
                val name = when (val n = it.optString("name")) {   // names of version 1.0
                    "ร้านคาราโอเกะ" -> "คาราโอเกะ"
                    "ร้านของฉัน" -> "เครื่องของฉัน"
                    else -> n
                }
                SavedShop(ShopAddr.fromJson(it.getJSONObject("addr")), name, it.optLong("last"))
            }
        } catch (e: Exception) {
            emptyList()
        }
        makeChannels()
        val cur = prefs.getString("current", null)
        shops.firstOrNull { it.addr.id == cur }?.let { connect(it) }
    }

    fun saveWho(v: String) {
        who = v.take(30)
        prefs.edit().putString("who", who).apply()
    }

    fun open(addr: ShopAddr) {
        val old = shops.firstOrNull { it.addr.id == addr.id }
        // a new owner QR for the same room adds the admin key; a customer QR never takes it away
        val merged = if (old != null && addr.admin.isEmpty() && old.addr.admin.isNotEmpty())
            addr.copy(admin = old.addr.admin) else addr
        val name = old?.name ?: if (merged.owner) "เครื่องของฉัน" else "คาราโอเกะ"
        val s = SavedShop(merged, name, System.currentTimeMillis())
        shops = listOf(s) + shops.filter { it.addr.id != addr.id }
        saveShops()
        connect(s)
    }

    fun rename(name: String) {
        val c = current ?: return
        val s = c.copy(name = name.trim().take(40).ifEmpty { c.name })
        shops = shops.map { if (it.addr.id == s.addr.id) s else it }
        current = s
        saveShops()
    }

    fun forget(s: SavedShop) {
        shops = shops.filter { it.addr.id != s.addr.id }
        saveShops()
    }

    fun leave() {
        poller?.cancel()
        link?.close()
        link = null
        current = null
        state = null
        prefs.edit().remove("current").apply()
        WatchService.stop(app)
    }

    private fun connect(s: SavedShop) {
        poller?.cancel()
        link?.close()
        state = null
        lastStatus.clear()
        told.clear()
        net = Net.Connecting
        current = s
        prefs.edit().putString("current", s.addr.id).apply()
        link = ShopLink(s.addr, phoneId) { up -> if (up) refresh() else net = Net.Connecting }
        poller = scope.launch {
            while (true) {
                if (uiVisible || hasWaiting()) refreshNow()
                delay(if (uiVisible) 3000 else 8000)
            }
        }
    }

    // the program's API; throws when the shop does not answer
    suspend fun call(path: String, vararg args: Pair<String, String>): JSONObject =
        (link ?: error("no shop")).call(path, args.toList())

    fun refresh() {
        scope.launch { refreshNow() }
    }

    private var busy = false
    private suspend fun refreshNow() {
        if (busy) return
        busy = true
        try {
            val d = call("state")
            state = parse(d)
            net = Net.Up
            watchTurns()
        } catch (e: Exception) {
            if (link?.up == true) net = Net.NoShop
        } finally {
            busy = false
        }
    }

    private fun parse(d: JSONObject): ShopState {
        fun songs(a: JSONArray?) = (0 until (a?.length() ?: 0)).map {
            val o = a!!.getJSONObject(it); Song(o.optString("title"), o.optString("artist"))
        }
        fun reqs(a: JSONArray?) = (0 until (a?.length() ?: 0)).map {
            val o = a!!.getJSONObject(it)
            Req(o.optInt("id"), o.optString("title"), o.optString("artist"), o.optString("who"), o.optString("status"))
        }
        val ce = d.optJSONArray("ce")
        val cs = d.optJSONArray("cs")
        val cheer = d.optJSONObject("cheer") ?: JSONObject()
        return ShopState(
            now = d.optJSONObject("now")?.let { Song(it.optString("title"), it.optString("artist")) },
            queue = songs(d.optJSONArray("queue")),
            mine = reqs(d.optJSONArray("mine")),
            pending = reqs(d.optJSONArray("pending")),
            owner = d.optBoolean("owner"),
            auto = d.optBoolean("auto"),
            cheerEmoji = cheer.optBoolean("e"),
            cheerSound = cheer.optBoolean("s"),
            emojis = (0 until (ce?.length() ?: 0)).map { ce!!.getString(it) },
            sounds = (0 until (cs?.length() ?: 0)).map { val p = cs!!.getJSONArray(it); p.getString(0) to p.getString(1) },
            ctl = d.optJSONObject("ctl")?.let { parseCtl(it) },
        )
    }

    fun parseCtl(it: JSONObject) = Ctl(
        it.optBoolean("playing"), it.optBoolean("paused"), it.optInt("vol"), it.optInt("volMax"), it.optBoolean("muted"),
        it.optInt("key"), it.optBoolean("midi"), it.optInt("bpm"), it.optInt("tempo"), it.optBoolean("vocalOff"),
        it.optBoolean("drumHold"), it.optDouble("songDb", 0.0),
        it.optJSONArray("pads")?.let { a -> (0 until a.length()).map { i -> a.getString(i) } }, it.optString("bank"),
    )

    // The owner's remote (SongRequestServer::control): runs a command, shows the new state at once.
    // Returns the reply (with "msg" when the program said no).
    suspend fun ctl(cmd: String, value: Int = 0, text: String = ""): JSONObject {
        val r = call("ctl", "do" to cmd, "v" to value.toString(), "t" to text)
        if (r.optBoolean("ok")) state = state?.copy(ctl = parseCtl(r))
        refresh()
        return r
    }

    // The screen remote's address this phone reaches (the computer may have more than one network)
    suspend fun firstReachable(urls: List<String>): String? = withContext(Dispatchers.IO) {
        val client = okhttp3.OkHttpClient.Builder()
            .connectTimeout(1500, java.util.concurrent.TimeUnit.MILLISECONDS)
            .readTimeout(2500, java.util.concurrent.TimeUnit.MILLISECONDS).build()
        urls.firstOrNull { u ->
            runCatching {
                client.newCall(okhttp3.Request.Builder().url(u).build()).execute().use { it.isSuccessful }
            }.getOrDefault(false)
        }
    }

    // A song of this phone is still to come: waiting for the owner, or in the queue / playing.
    fun hasWaiting(): Boolean {
        val s = state ?: return false
        val inShow = (listOfNotNull(s.now) + s.queue).map { it.title }.toSet()
        return s.mine.any { it.status == "pending" || (it.status == "approved" && it.title in inShow) }
    }

    fun isMine(song: Song): Boolean = state?.mine?.any { it.status == "approved" && it.title == song.title } == true

    // Notifications: approved / not approved, next in the queue, playing now. Each once.
    private fun watchTurns() {
        val s = state ?: return
        for (r in s.mine) {
            val before = lastStatus[r.id]
            lastStatus[r.id] = r.status
            if (before == "pending" && r.status == "approved") tell("ok:${r.id}", "เจ้าของอนุมัติแล้ว", r.title)
            if (before == "pending" && r.status == "rejected") tell("no:${r.id}", "เพลงนี้ไม่ได้รับอนุมัติ", r.title)
            if (r.status != "approved") continue
            if (s.now?.title == r.title) tell("now:${r.id}", "ถึงคิวเพลงของคุณแล้ว 🎤", r.title)
            else if (s.queue.firstOrNull()?.title == r.title) tell("next:${r.id}", "เพลงถัดไปเป็นของคุณ เตรียมตัวได้เลย", r.title)
        }
        // the watch starts while the app is on screen (Android does not allow it from the background)
        if (hasWaiting()) { if (uiVisible) WatchService.start(app) } else WatchService.stop(app)
    }

    private fun tell(key: String, title: String, text: String) {
        if (!told.add(key) || uiVisible) return
        if (Build.VERSION.SDK_INT >= 33 &&
            ContextCompat.checkSelfPermission(app, Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) return
        val open = PendingIntent.getActivity(app, 0, Intent(app, MainActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP), PendingIntent.FLAG_IMMUTABLE)
        val n = NotificationCompat.Builder(app, "turn")
            .setSmallIcon(R.drawable.ic_mic)
            .setContentTitle(title)
            .setContentText(text)
            .setPriority(NotificationCompat.PRIORITY_HIGH)
            .setContentIntent(open)
            .setAutoCancel(true)
            .build()
        NotificationManagerCompat.from(app).notify(key.hashCode(), n)
    }

    private fun makeChannels() {
        if (Build.VERSION.SDK_INT < 26) return
        val nm = app.getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(NotificationChannel("turn", "คิวเพลงของคุณ", NotificationManager.IMPORTANCE_HIGH))
        nm.createNotificationChannel(NotificationChannel("watch", "รอคิวเพลง (ทำงานเบื้องหลัง)", NotificationManager.IMPORTANCE_LOW))
    }

    private fun saveShops() {
        val a = JSONArray()
        shops.take(10).forEach { a.put(JSONObject().put("addr", it.addr.toJson()).put("name", it.name).put("last", it.last)) }
        prefs.edit().putString("shops", a.toString()).apply()
    }
}
