package com.pthk.remote

import android.widget.Toast
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Badge
import androidx.compose.material3.BadgedBox
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.NavigationBar
import androidx.compose.material3.NavigationBarItem
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.launch

private val Pink = Color(0xFFFF4F9A)
private val Violet = Color(0xFF8B5CF6)
private val Green = Color(0xFF22C55E)
private val Amber = Color(0xFFF59E0B)
private val Red = Color(0xFFEF4444)
private val Dim = Color(0xFFB8B0D0)

@Composable
fun PthkTheme(content: @Composable () -> Unit) {
    MaterialTheme(
        colorScheme = darkColorScheme(
            primary = Pink, onPrimary = Color.White, secondary = Violet,
            background = Color(0xFF120E1F), surface = Color(0xFF120E1F),
            surfaceVariant = Color(0xFF221B36), surfaceContainer = Color(0xFF1A1529),
            onSurface = Color(0xFFF3F0FA), onSurfaceVariant = Dim,
        ),
        content = content,
    )
}

@Composable
fun AppScreen(onScan: () -> Unit, onOpenText: (String) -> Boolean, onAskNotify: () -> Unit, onScreen: (String) -> Unit) {
    Surface(Modifier.fillMaxSize(), color = MaterialTheme.colorScheme.background) {
        if (Shop.current == null) WelcomeScreen(onScan, onOpenText)
        else MainScreen(onScan, onAskNotify, onScreen)
    }
}

// ---- no shop yet: scan the QR code on the shop's screen ---------------------------------------
@Composable
private fun WelcomeScreen(onScan: () -> Unit, onOpenText: (String) -> Boolean) {
    var text by rememberSaveable { mutableStateOf("") }
    Column(
        Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(24.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        Spacer(Modifier.height(40.dp))
        Text("🎤", fontSize = 64.sp)
        Text("PTHK ขอเพลง", fontSize = 30.sp, fontWeight = FontWeight.Bold, color = Pink)
        Text("ขอเพลง เชียร์ และคุมคาราโอเกะ จากมือถือของคุณ", color = Dim)
        Spacer(Modifier.height(32.dp))
        Button(onClick = onScan, Modifier.fillMaxWidth().height(64.dp), shape = RoundedCornerShape(16.dp)) {
            Text("📷  สแกน QR บนจอคาราโอเกะ", fontSize = 18.sp)
        }
        Spacer(Modifier.height(20.dp))
        OutlinedTextField(text, { text = it }, Modifier.fillMaxWidth(), singleLine = true,
            label = { Text("หรือวางลิงก์ / รหัสห้อง") })
        TextButton(onClick = { if (onOpenText(text)) text = "" }, enabled = text.isNotBlank()) { Text("เชื่อมต่อ") }
        if (Shop.shops.isNotEmpty()) {
            Spacer(Modifier.height(16.dp))
            Text("เครื่องที่เคยต่อ", Modifier.fillMaxWidth(), fontWeight = FontWeight.Bold)
            Shop.shops.forEach { s ->
                Card(Modifier.fillMaxWidth().padding(top = 8.dp).clickable { Shop.open(s.addr) }) {
                    Row(Modifier.padding(16.dp), verticalAlignment = Alignment.CenterVertically) {
                        Column(Modifier.weight(1f)) {
                            Text(s.name, fontWeight = FontWeight.Bold)
                            Text((if (s.addr.online) "ผ่านอินเทอร์เน็ต" else "ผ่าน Wi-Fi วงเดียวกัน") +
                                (if (s.addr.owner) " · เจ้าของ" else ""), color = Dim, fontSize = 13.sp)
                        }
                        TextButton(onClick = { Shop.forget(s) }) { Text("ลบ", color = Dim) }
                    }
                }
            }
        }
    }
}

// ---- in a shop ----------------------------------------------------------------------------------
@Composable
private fun MainScreen(onScan: () -> Unit, onAskNotify: () -> Unit, onScreen: (String) -> Unit) {
    val st = Shop.state
    val owner = st?.owner == true
    var tab by rememberSaveable { mutableIntStateOf(0) }
    if (tab == 3 && !owner) tab = 0
    var menu by remember { mutableStateOf(false) }
    var renaming by remember { mutableStateOf(false) }

    Scaffold(
        topBar = {
            Column(Modifier.background(MaterialTheme.colorScheme.surfaceContainer).padding(top = 28.dp)) {
                Row(Modifier.padding(horizontal = 16.dp, vertical = 8.dp), verticalAlignment = Alignment.CenterVertically) {
                    Column(Modifier.weight(1f)) {
                        Text(Shop.current?.name.orEmpty(), fontSize = 20.sp, fontWeight = FontWeight.Bold,
                            maxLines = 1, overflow = TextOverflow.Ellipsis)
                        NetLine(owner)
                    }
                    Box {
                        TextButton(onClick = { menu = true }) { Text("เมนู ▾") }
                        DropdownMenu(menu, { menu = false }) {
                            DropdownMenuItem({ Text("📷 สแกน QR เครื่องอื่น") }, { menu = false; onScan() })
                            DropdownMenuItem({ Text("✏️ ตั้งชื่อเครื่องนี้") }, { menu = false; renaming = true })
                            DropdownMenuItem({ Text("🚪 เลิกเชื่อมต่อ") }, { menu = false; Shop.leave() })
                        }
                    }
                }
            }
        },
        bottomBar = {
            NavigationBar {
                NavigationBarItem(tab == 0, { tab = 0 }, { Text("🔎", fontSize = 20.sp) }, label = { Text("ขอเพลง") })
                NavigationBarItem(tab == 1, { tab = 1 }, { Text("🎵", fontSize = 20.sp) }, label = { Text("คิวเพลง") })
                NavigationBarItem(tab == 2, { tab = 2 }, { Text("🎉", fontSize = 20.sp) }, label = { Text("เชียร์") })
                if (owner) NavigationBarItem(tab == 3, { tab = 3 }, {
                    val n = st?.pending?.size ?: 0
                    BadgedBox(badge = { if (n > 0) Badge { Text("$n") } }) { Text("🎛️", fontSize = 20.sp) }
                }, label = { Text("รีโมต") })
            }
        },
    ) { pad ->
        Box(Modifier.padding(pad).fillMaxSize()) {
            when (tab) {
                0 -> SearchTab(onAskNotify)
                1 -> QueueTab()
                2 -> CheerTab()
                3 -> RemoteTab(onScreen)
            }
        }
    }
    if (renaming) {
        var name by remember { mutableStateOf(Shop.current?.name.orEmpty()) }
        AlertDialog(
            onDismissRequest = { renaming = false },
            title = { Text("ตั้งชื่อเครื่อง") },
            text = { OutlinedTextField(name, { name = it }, singleLine = true) },
            confirmButton = { TextButton({ Shop.rename(name); renaming = false }) { Text("บันทึก") } },
            dismissButton = { TextButton({ renaming = false }) { Text("ยกเลิก") } },
        )
    }
}

@Composable
private fun NetLine(owner: Boolean) {
    val (color, text) = when (Shop.net) {
        Net.Up -> Green to ("เชื่อมต่อแล้ว" + if (owner) " · เจ้าของ" else "")
        Net.Connecting -> Amber to "กำลังเชื่อมต่อ..."
        Net.NoShop -> Red to if (Shop.current?.addr?.online == false)
            "เครื่องไม่ตอบ (ถ้าเพิ่งเปิดโปรแกรมใหม่ ให้สแกน QR ใหม่)" else "โปรแกรมยังไม่เปิดระบบขอเพลง"
    }
    Row(verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.size(8.dp).background(color, CircleShape))
        Spacer(Modifier.width(6.dp))
        Text(text, color = Dim, fontSize = 13.sp, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

@Composable
private fun WhoField() {
    OutlinedTextField(Shop.who, { Shop.saveWho(it) }, Modifier.fillMaxWidth(), singleLine = true,
        label = { Text("ชื่อ / โต๊ะ (ขึ้นจอตอนขอเพลงและเชียร์)") })
}

private data class Found(val key: String, val title: String, val artist: String, val seconds: Int)

private fun dur(s: Int) = if (s > 0) "${s / 60}:${(s % 60).toString().padStart(2, '0')}" else ""

// ---- search and request -----------------------------------------------------------------------
@Composable
private fun SearchTab(onAskNotify: () -> Unit) {
    val ctx = LocalContext.current
    val scope = rememberCoroutineScope()
    var q by rememberSaveable { mutableStateOf("") }
    var found by remember { mutableStateOf(listOf<Found>()) }
    var note by remember { mutableStateOf("") }
    var sending by remember { mutableStateOf("") }
    val focus = LocalFocusManager.current

    fun search(src: String) {
        if (q.isBlank()) return
        focus.clearFocus()
        note = if (src == "yt") "กำลังค้นจาก YouTube..." else "กำลังค้นหา..."
        found = emptyList()
        scope.launch {
            try {
                val d = Shop.call("search", "q" to q.trim(), "src" to src)
                val a = d.optJSONArray("items")
                found = (0 until (a?.length() ?: 0)).map {
                    val o = a!!.getJSONObject(it)
                    Found(o.optString("key"), o.optString("title"), o.optString("artist"), o.optInt("seconds"))
                }
                note = d.optString("msg").ifEmpty { if (found.isEmpty()) "ไม่พบเพลง" else "" }
            } catch (e: Exception) {
                note = "เครื่องไม่ตอบ (ระบบขอเพลงอาจปิดอยู่)"
            }
        }
    }

    fun request(it: Found) {
        onAskNotify()
        sending = it.key
        scope.launch {
            try {
                val d = Shop.call("request", "key" to it.key, "title" to it.title, "artist" to it.artist,
                    "seconds" to it.seconds.toString(), "who" to Shop.who.trim())
                Toast.makeText(ctx, d.optString("msg").ifEmpty { "ส่งคำขอแล้ว" }, Toast.LENGTH_SHORT).show()
            } catch (e: Exception) {
                Toast.makeText(ctx, "ส่งไม่สำเร็จ เครื่องไม่ตอบ", Toast.LENGTH_SHORT).show()
            }
            sending = ""
            Shop.refresh()
        }
    }

    LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        item { WhoField() }
        item {
            OutlinedTextField(q, { q = it }, Modifier.fillMaxWidth(), singleLine = true,
                label = { Text("ชื่อเพลง / นักร้อง / รหัสเพลง") },
                keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search),
                keyboardActions = KeyboardActions(onSearch = { search("lib") }))
        }
        item {
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Button({ search("lib") }, Modifier.weight(1f)) { Text("ค้นในเครื่อง") }
                OutlinedButton({ search("yt") }, Modifier.weight(1f)) { Text("ค้น YouTube") }
            }
        }
        if (note.isNotEmpty()) item { Text(note, color = Dim, modifier = Modifier.padding(8.dp)) }
        items(found) { f ->
            Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceVariant)) {
                Row(Modifier.padding(12.dp), verticalAlignment = Alignment.CenterVertically) {
                    Column(Modifier.weight(1f)) {
                        Text(f.title, fontWeight = FontWeight.Bold)
                        Text(listOf(f.artist, dur(f.seconds)).filter { it.isNotBlank() }.joinToString("  "),
                            color = Dim, fontSize = 13.sp)
                    }
                    Button({ request(f) }, enabled = sending.isEmpty()) {
                        Text(if (sending == f.key) "..." else "ขอเพลง")
                    }
                }
            }
        }
    }
}

// ---- queue and my requests ----------------------------------------------------------------------
private val statusText = mapOf("pending" to "รออนุมัติ", "approved" to "เข้าคิวแล้ว", "rejected" to "ไม่อนุมัติ")
private val statusColor = mapOf("pending" to Amber, "approved" to Green, "rejected" to Red)

@Composable
private fun QueueTab() {
    val st = Shop.state
    val owner = st?.owner == true && st.ctl != null
    val ctx = LocalContext.current
    val scope = rememberCoroutineScope()
    var ask by remember { mutableStateOf<Pair<String, () -> Unit>?>(null) }
    fun q(cmd: String, i: Int, s: Song) = scope.launch { tellIfNo(ctx) { Shop.ctl(cmd, i, s.title) } }
    ask?.let { (text, go) -> Confirm(text, { ask = null }) { ask = null; go() } }
    LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        item { Heading("กำลังเล่น") }
        item {
            val now = st?.now
            if (now == null) Text("ยังไม่มีเพลงเล่นอยู่", color = Dim)
            else SongCard("▶", now, Shop.isMine(now), highlight = true)
        }
        item { Heading("คิวถัดไป") }
        if (st == null || st.queue.isEmpty()) item { Text("ยังไม่มีเพลงในคิว", color = Dim) }
        else itemsIndexed(st.queue) { i, s ->
            SongCard("${i + 1}.", s, Shop.isMine(s), actions = if (!owner) null else { {
                SmallBtn("▲", i > 0) { q("qup", i, s) }
                SmallBtn("▼", i < st.queue.size - 1) { q("qdown", i, s) }
                SmallBtn("▶") { ask = "เล่นเพลงนี้เลย?\n${s.title}" to { q("qplay", i, s) } }
                SmallBtn("✕") { ask = "เอาออกจากคิว?\n${s.title}" to { q("qdel", i, s) } }
            } })
        }
        item { Heading("เพลงที่ฉันขอ") }
        if (st == null || st.mine.isEmpty()) item { Text("ยังไม่ได้ขอเพลง", color = Dim) }
        else items(st.mine.reversed()) { r ->
            Row(Modifier.fillMaxWidth().padding(vertical = 4.dp), verticalAlignment = Alignment.CenterVertically) {
                Text(r.title, Modifier.weight(1f), maxLines = 1, overflow = TextOverflow.Ellipsis)
                Chip(statusText[r.status] ?: r.status, statusColor[r.status] ?: Dim)
            }
        }
    }
}

@Composable
private fun Heading(t: String) {
    Text(t, fontWeight = FontWeight.Bold, fontSize = 17.sp, color = Pink, modifier = Modifier.padding(top = 8.dp))
}

@Composable
private fun Chip(text: String, color: Color) {
    Text(text, color = color, fontSize = 12.sp,
        modifier = Modifier.background(color.copy(alpha = 0.15f), RoundedCornerShape(50)).padding(horizontal = 10.dp, vertical = 4.dp))
}

@Composable
private fun SongCard(mark: String, s: Song, mine: Boolean, highlight: Boolean = false,
                     actions: (@Composable () -> Unit)? = null) {
    Card(colors = CardDefaults.cardColors(
        containerColor = if (highlight) Violet.copy(alpha = 0.25f) else MaterialTheme.colorScheme.surfaceVariant)) {
        Row(Modifier.padding(12.dp), verticalAlignment = Alignment.CenterVertically) {
            Text(mark, Modifier.width(28.dp), color = Dim)
            Column(Modifier.weight(1f)) {
                Text(s.title, fontWeight = FontWeight.Bold)
                if (s.artist.isNotBlank()) Text(s.artist, color = Dim, fontSize = 13.sp)
            }
            if (mine) Chip("เพลงของคุณ", Pink)
            actions?.invoke()
        }
    }
}

@Composable
private fun SmallBtn(text: String, enabled: Boolean = true, onClick: () -> Unit) {
    TextButton(onClick, enabled = enabled, contentPadding = PaddingValues(horizontal = 6.dp),
        modifier = Modifier.width(40.dp)) { Text(text, fontSize = 18.sp) }
}

@Composable
private fun Confirm(text: String, onCancel: () -> Unit, onOk: () -> Unit) {
    AlertDialog(
        onDismissRequest = onCancel,
        text = { Text(text, fontSize = 17.sp) },
        confirmButton = { TextButton(onOk) { Text("ตกลง") } },
        dismissButton = { TextButton(onCancel) { Text("ยกเลิก") } },
    )
}

// runs a remote command; shows the program's "no" (or no answer) as a toast
private suspend fun tellIfNo(ctx: android.content.Context, f: suspend () -> org.json.JSONObject) {
    try {
        val r = f()
        r.optString("msg").takeIf { it.isNotEmpty() }?.let { Toast.makeText(ctx, it, Toast.LENGTH_SHORT).show() }
    } catch (e: Exception) {
        Toast.makeText(ctx, "เครื่องไม่ตอบ", Toast.LENGTH_SHORT).show()
    }
}

// ---- cheers -------------------------------------------------------------------------------------
@Composable
private fun CheerTab() {
    val st = Shop.state
    val ctx = LocalContext.current
    val haptic = LocalHapticFeedback.current
    val scope = rememberCoroutineScope()
    var coolUntil by remember { mutableLongStateOf(0L) }

    fun cheer(kind: String, i: Int) {
        val now = System.currentTimeMillis()
        if (now < coolUntil) return
        coolUntil = now + 1500
        haptic.performHapticFeedback(HapticFeedbackType.LongPress)
        scope.launch {
            try {
                val d = Shop.call("cheer", kind to i.toString(), "who" to Shop.who.trim())
                d.optString("msg").takeIf { it.isNotEmpty() }?.let { Toast.makeText(ctx, it, Toast.LENGTH_SHORT).show() }
            } catch (e: Exception) {
                Toast.makeText(ctx, "เครื่องไม่ตอบ", Toast.LENGTH_SHORT).show()
            }
        }
    }

    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
        WhoField()
        if (st == null) { Text("กำลังโหลด...", color = Dim); return@Column }
        if (!st.cheerEmoji && !st.cheerSound) { Text("เจ้าของปิดการเชียร์ไว้", color = Dim); return@Column }
        if (st.cheerEmoji) {
            Heading("เชียร์ขึ้นจอ")
            st.emojis.withIndex().chunked(4).forEach { row ->
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    row.forEach { (i, e) ->
                        Button({ cheer("e", i) }, Modifier.weight(1f).height(64.dp),
                            colors = ButtonDefaults.buttonColors(containerColor = MaterialTheme.colorScheme.surfaceVariant)) {
                            Text(e, fontSize = 28.sp)
                        }
                    }
                    repeat(4 - row.size) { Spacer(Modifier.weight(1f)) }
                }
            }
        }
        if (st.cheerSound) {
            Heading("เสียงเชียร์")
            st.sounds.withIndex().chunked(2).forEach { row ->
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    row.forEach { (i, s) ->
                        Button({ cheer("s", i) }, Modifier.weight(1f).height(56.dp),
                            colors = ButtonDefaults.buttonColors(containerColor = Violet)) {
                            Text("${s.first} ${s.second}", fontSize = 16.sp)
                        }
                    }
                    repeat(2 - row.size) { Spacer(Modifier.weight(1f)) }
                }
            }
        }
    }
}

// ---- the owner's remote: the program's main controls, the screen remote, requests ---------------
@Composable
private fun RemoteTab(onScreen: (String) -> Unit) {
    val st = Shop.state ?: return
    val ctx = LocalContext.current
    val scope = rememberCoroutineScope()
    var ask by remember { mutableStateOf<Pair<String, () -> Unit>?>(null) }
    fun send(path: String, vararg args: Pair<String, String>) {
        scope.launch { tellIfNo(ctx) { Shop.call(path, *args).also { Shop.refresh() } } }
    }
    fun ctl(cmd: String, v: Int = 0) = scope.launch { tellIfNo(ctx) { Shop.ctl(cmd, v) } }
    fun sure(text: String, cmd: String) { ask = text to { ctl(cmd) } }
    ask?.let { (text, go) -> Confirm(text, { ask = null }) { ask = null; go() } }
    val c = st.ctl
    LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
        if (c == null) item { Text("โปรแกรมรุ่นนี้ยังคุมจากมือถือไม่ได้ (อัปเดตโปรแกรมก่อน)", color = Dim) }
        else {
            item { PlayCard(st.now, c, ::ctl, ::sure) }
            item { SongCtlCard(c, ::ctl) }
            item { VolumeCard(c, ::ctl) }
            item { PadsCard(c, ::ctl) }
        }
        item {
            OutlinedButton({
                scope.launch {
                    tellIfNo(ctx) {
                        Shop.ctl("screen").also { r ->
                            val urls = r.optJSONArray("screen")?.let { a -> (0 until a.length()).map { a.getString(it) } }
                            if (!urls.isNullOrEmpty()) {
                                val u = Shop.firstReachable(urls)
                                if (u != null) onScreen(u)
                                else Toast.makeText(ctx, "เปิดจอรีโมตไม่ได้: มือถือต้องต่อ Wi-Fi วงเดียวกับคอมพิวเตอร์",
                                    Toast.LENGTH_LONG).show()
                            }
                        }
                    }
                }
            }, Modifier.fillMaxWidth().height(56.dp)) { Text("🖥️ จอรีโมตเต็ม (ทุกเมนูของโปรแกรม)") }
            Text("จอรีโมตเต็มใช้ได้เมื่อมือถือต่อ Wi-Fi วงเดียวกับคอมพิวเตอร์", color = Dim, fontSize = 12.sp,
                modifier = Modifier.padding(top = 4.dp))
        }
        item { HorizontalDivider() }
        item { Heading("ขอเพลงจากมือถือ") }
        item { SwitchRow("อนุมัติอัตโนมัติ", st.auto) { send("auto", "on" to if (it) "1" else "0") } }
        item { SwitchRow("เชียร์อิโมจิขึ้นจอ", st.cheerEmoji) { send("cheercfg", "e" to if (it) "1" else "0") } }
        item { SwitchRow("เสียงเชียร์", st.cheerSound) { send("cheercfg", "s" to if (it) "1" else "0") } }
        item { Text("คำขอที่รออนุมัติ", fontWeight = FontWeight.Bold, modifier = Modifier.padding(top = 4.dp)) }
        if (st.pending.isEmpty()) item { Text("ยังไม่มีคำขอ", color = Dim) }
        items(st.pending) { r ->
            Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceVariant)) {
                Row(Modifier.padding(12.dp), verticalAlignment = Alignment.CenterVertically) {
                    Column(Modifier.weight(1f)) {
                        Text(r.title, fontWeight = FontWeight.Bold)
                        Text("${r.who.ifBlank { "ไม่ระบุชื่อ" }} · ${r.artist}", color = Dim, fontSize = 13.sp,
                            maxLines = 1, overflow = TextOverflow.Ellipsis)
                    }
                    Button({ send("decide", "id" to r.id.toString(), "ok" to "1") },
                        colors = ButtonDefaults.buttonColors(containerColor = Green)) { Text("อนุมัติ") }
                    Spacer(Modifier.width(6.dp))
                    OutlinedButton({ send("decide", "id" to r.id.toString(), "ok" to "0") }) { Text("ไม่") }
                }
            }
        }
    }
}

@Composable
private fun CtlCard(title: String, content: @Composable () -> Unit) {
    Card(colors = CardDefaults.cardColors(containerColor = Violet.copy(alpha = 0.18f))) {
        Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            Text(title, fontWeight = FontWeight.Bold, color = Pink)
            content()
        }
    }
}

@Composable
private fun BigBtn(text: String, modifier: Modifier, enabled: Boolean = true, color: Color = Pink, onClick: () -> Unit) {
    Button(onClick, modifier.height(52.dp), enabled = enabled, contentPadding = PaddingValues(horizontal = 4.dp),
        colors = ButtonDefaults.buttonColors(containerColor = color)) { Text(text, fontSize = 15.sp, maxLines = 1) }
}

private val Soft = Color(0xFF3A2F5C)

@Composable
private fun PlayCard(now: Song?, c: Ctl, ctl: (String, Int) -> Unit, sure: (String, String) -> Unit) {
    CtlCard("เล่นเพลง") {
        Text(if (now == null) "ยังไม่มีเพลงเล่นอยู่" else (if (c.paused) "⏸ " else "▶ ") + now.title,
            maxLines = 1, overflow = TextOverflow.Ellipsis)
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            BigBtn("⏮ ก่อนหน้า", Modifier.weight(1f), color = Soft) { sure("ไปเพลงก่อนหน้า?", "prev") }
            BigBtn(if (c.paused || !c.playing) "▶ เล่น" else "⏸ พัก", Modifier.weight(1f)) {
                ctl(if (c.playing) "pause" else "play", 0)
            }
            BigBtn("⏭ ถัดไป", Modifier.weight(1f), color = Violet) { sure("ข้ามไปเพลงถัดไป?", "next") }
        }
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            BigBtn("⏹ หยุด", Modifier.weight(1f), c.playing, Soft) { sure("หยุดเพลง?", "stop") }
            BigBtn("🔁 เริ่มใหม่", Modifier.weight(1f), c.playing, Soft) { sure("เริ่มเพลงนี้ใหม่?", "restart") }
            BigBtn("🏁 จบเพลง", Modifier.weight(1f), c.playing, Soft) { sure("จบเพลงนี้ (ค่อย ๆ จบ)?", "end") }
        }
    }
}

@Composable
private fun StepRow(label: String, value: String, enabled: Boolean = true, onStep: (Int) -> Unit) {
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        OutlinedButton({ onStep(-1) }, enabled = enabled) { Text("−", fontSize = 20.sp) }
        Column(Modifier.weight(1f), horizontalAlignment = Alignment.CenterHorizontally) {
            Text(label, color = Dim, fontSize = 13.sp)
            Text(value, fontSize = 17.sp, fontWeight = FontWeight.Bold)
        }
        OutlinedButton({ onStep(1) }, enabled = enabled) { Text("+", fontSize = 20.sp) }
    }
}

private fun signed(n: Int) = if (n > 0) "+$n" else "$n"

@Composable
private fun SongCtlCard(c: Ctl, ctl: (String, Int) -> Unit) {
    CtlCard("เพลงที่กำลังเล่น") {
        StepRow("คีย์", signed(c.key), c.playing) { ctl("key", it) }
        StepRow("ความเร็ว", if (c.midi) "${c.bpm} (${signed(c.tempo)})" else "เฉพาะเพลง MIDI", c.midi) { ctl("tempo", it) }
        StepRow("ความดังเพลงนี้", "%+.0f dB".format(c.songDb), c.playing) { ctl("songvol", it) }
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            BigBtn(if (c.vocalOff) "🎤 เสียงร้อง: ปิด" else "🎤 เสียงร้อง: เปิด", Modifier.weight(1f),
                color = if (c.vocalOff) Soft else Violet) { ctl("vocal", 0) }
            BigBtn(if (c.drumHold) "🥁 ค้างกลอง: อยู่" else "🥁 ค้างกลอง", Modifier.weight(1f), c.midi,
                if (c.drumHold) Amber else Soft) { ctl("drum", 0) }
        }
    }
}

@Composable
private fun VolumeCard(c: Ctl, ctl: (String, Int) -> Unit) {
    CtlCard("เสียงหลัก") {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            OutlinedButton({ ctl("vol", -1) }) { Text("🔉 −") }
            Column(Modifier.weight(1f), horizontalAlignment = Alignment.CenterHorizontally) {
                Text(if (c.muted) "ปิดเสียงอยู่" else "${if (c.volMax > 0) c.vol * 100 / c.volMax else c.vol}%", fontSize = 15.sp)
                Box(Modifier.fillMaxWidth().height(6.dp).background(Dim.copy(alpha = 0.25f), RoundedCornerShape(3.dp))) {
                    Box(Modifier.fillMaxWidth(if (c.volMax > 0) c.vol.toFloat() / c.volMax else 0f).height(6.dp)
                        .background(if (c.muted) Dim else Pink, RoundedCornerShape(3.dp)))
                }
            }
            OutlinedButton({ ctl("vol", 1) }) { Text("🔊 +") }
        }
        BigBtn(if (c.muted) "🔈 เปิดเสียง" else "🔇 ปิดเสียง", Modifier.fillMaxWidth(), color = Soft) { ctl("mute", 0) }
    }
}

@Composable
private fun PadsCard(c: Ctl, ctl: (String, Int) -> Unit) {
    CtlCard("แป้นเสียง" + if (c.bank.isNotEmpty()) " · ${c.bank}" else "") {
        val pads = c.pads
        if (pads == null) {
            BigBtn("โหลดแป้นเสียง", Modifier.fillMaxWidth(), color = Soft) { ctl("pads", 0) }
            return@CtlCard
        }
        pads.withIndex().chunked(3).forEach { row ->
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                row.forEach { (i, name) ->
                    Button({ ctl("pad", i) }, Modifier.weight(1f).height(60.dp), contentPadding = PaddingValues(4.dp),
                        colors = ButtonDefaults.buttonColors(containerColor = Soft)) {
                        Text("${i + 1}\n$name", fontSize = 12.sp, maxLines = 2, overflow = TextOverflow.Ellipsis,
                            lineHeight = 14.sp)
                    }
                }
            }
        }
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            BigBtn("🔀 ชุดถัดไป", Modifier.weight(1f), color = Violet) { ctl("bank", 0) }
            BigBtn("⏹ หยุดเสียง", Modifier.weight(1f), color = Soft) { ctl("padstop", 0) }
        }
    }
}

@Composable
private fun SwitchRow(text: String, on: Boolean, onChange: (Boolean) -> Unit) {
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        Text(text, Modifier.weight(1f), fontSize = 16.sp)
        Switch(on, onChange)
    }
}
