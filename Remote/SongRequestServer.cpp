#include "Remote/SongRequestServer.h"
#include "Dialogs/YouTube.h"

#include "Remote/RoomCrypto.h"

#include <QDateTime>
#include <QFile>
#include <QRegularExpression>
#include <QJsonDocument>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRandomGenerator>
#include <QUrlQuery>

static const int kMaxRequest = 16 * 1024;
static const int kMaxPendingPerPhone = 3;
static const int kCheerGapMs = 1200;           // one cheer per phone in this time

static QString randomToken()
{
    static const char alphabet[] = "abcdefghijkmnpqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    QString t;
    for (int i = 0; i < 12; i++)
        t += QChar(alphabet[QRandomGenerator::global()->bounded(int(sizeof(alphabet)) - 1)]);
    return t;
}

SongRequestServer::SongRequestServer(QObject *parent) : QObject(parent)
{
    clock.start();
    connect(&server, &QTcpServer::newConnection, this, &SongRequestServer::onNewConnection);
}

SongRequestServer::~SongRequestServer()
{
    stop();
}

bool SongRequestServer::start(const QString &ip)
{
    stop();
    ipText = ip;
    custToken = randomToken();
    ownerToken = randomToken();
    for (quint16 p = 8780; p < 8790; p++)
        if (server.listen(QHostAddress::AnyIPv4, p))
            return true;
    return false;
}

void SongRequestServer::stop()
{
    if (server.isListening())
        server.close();
    for (QTcpSocket *s : findChildren<QTcpSocket *>()) {
        s->disconnect(this);
        s->abort();
        s->deleteLater();
    }
    custToken.clear();
    ownerToken.clear();
}

QString SongRequestServer::customerUrl() const
{
    return isRunning() ? QString("http://%1:%2/?k=%3").arg(ipText).arg(server.serverPort()).arg(custToken) : QString();
}

QString SongRequestServer::ownerUrl() const
{
    return isRunning() ? QString("http://%1:%2/?k=%3").arg(ipText).arg(server.serverPort()).arg(ownerToken) : QString();
}

void SongRequestServer::setAutoApprove(bool on)
{
    autoOk = on;
    if (on)                             // what is waiting goes into the queue as well
        for (const Request &r : pending())
            decide(r.id, true);
    emit requestsChanged();
}

QList<SongRequestServer::Request> SongRequestServer::pending() const
{
    QList<Request> out;
    for (const Request &r : requests)
        if (r.status == "pending")
            out << r;
    return out;
}

void SongRequestServer::decide(int id, bool approve)
{
    for (Request &r : requests)
        if (r.id == id && r.status == "pending") {
            r.status = (approve && addToQueue && addToQueue(r)) ? "approved" : "rejected";
            emit requestsChanged();
            return;
        }
}

// ---- HTTP -------------------------------------------------------------------------------------

void SongRequestServer::onNewConnection()
{
    while (server.hasPendingConnections()) {
        QTcpSocket *s = server.nextPendingConnection();
        s->setParent(this);
        connect(s, &QTcpSocket::readyRead, this, [this, s]() { onReadyRead(s); });
        connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
    }
}

void SongRequestServer::onReadyRead(QTcpSocket *s)
{
    QByteArray buf = s->property("buf").toByteArray() + s->readAll();
    while (!buf.isEmpty()) {
        if (buf.size() > kMaxRequest * 2) { s->abort(); return; }
        const int headEnd = buf.indexOf("\r\n\r\n");
        if (headEnd < 0)
            break;
        const QList<QByteArray> lines = buf.left(headEnd).split('\n');
        const QList<QByteArray> reqLine = lines.value(0).trimmed().split(' ');
        if (reqLine.size() < 2) { s->abort(); return; }
        int contentLength = 0;
        for (int i = 1; i < lines.size(); i++) {
            const QByteArray l = lines[i].trimmed();
            if (l.toLower().startsWith("content-length:"))
                contentLength = l.mid(15).trimmed().toInt();
        }
        if (contentLength < 0 || contentLength > kMaxRequest) { s->abort(); return; }
        const int total = headEnd + 4 + contentLength;
        if (buf.size() < total)
            break;
        const QByteArray body = buf.mid(headEnd + 4, contentLength);
        buf.remove(0, total);
        const QByteArray target = reqLine[1];
        const int q = target.indexOf('?');
        handle(s, reqLine[0], QString::fromLatin1(q >= 0 ? target.left(q) : target),
               q >= 0 ? target.mid(q + 1) : QByteArray(), body);
    }
    s->setProperty("buf", buf);
}

void SongRequestServer::reply(QTcpSocket *s, int code, const QByteArray &contentType, const QByteArray &body)
{
    QByteArray out = "HTTP/1.1 " + QByteArray::number(code) + (code == 200 ? " OK" : code == 403 ? " Forbidden" : " Not Found") + "\r\n";
    out += "Content-Type: " + contentType + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n";
    out += "Cache-Control: no-store\r\nConnection: keep-alive\r\n\r\n" + body;
    s->write(out);
}

void SongRequestServer::replyJson(QTcpSocket *s, const QJsonObject &o)
{
    reply(s, 200, "application/json; charset=utf-8", QJsonDocument(o).toJson(QJsonDocument::Compact));
}

QJsonObject SongRequestServer::stateFor(const QString &client, bool owner) const
{
    QJsonObject st = queueState ? queueState() : QJsonObject();
    QJsonArray mine, pend;
    for (const Request &r : requests) {
        QJsonObject o{ { "id", r.id }, { "title", r.title }, { "artist", r.artist }, { "who", r.who }, { "status", r.status } };
        if (r.ip == client && clock.elapsed() - r.time < 3 * 3600 * 1000)
            mine.append(o);
        if (owner && r.status == "pending")
            pend.append(o);
    }
    QJsonArray last;                    // the newest few of this phone
    for (int i = qMax(0, mine.size() - 8); i < mine.size(); i++)
        last.append(mine[i]);
    st["mine"] = last;
    st["cheer"] = QJsonObject{ { "e", cheerEmojiOn }, { "s", cheerSoundOn } };
    QJsonArray sounds;
    for (const CheerSound &c : cheerSounds())
        sounds.append(QJsonArray{ c.emoji, c.label });
    st["ce"] = QJsonArray::fromStringList(cheerEmojis());
    st["cs"] = sounds;
    st["owner"] = owner;
    if (owner) {
        st["pending"] = pend;
        st["auto"] = autoOk;
        if (control)
            st["ctl"] = control(QString(), 0, QString());
    }
    return st;
}

void SongRequestServer::handle(QTcpSocket *s, const QByteArray &method, const QString &path,
                               const QByteArray &query, const QByteArray &body)
{
    Q_UNUSED(method);
    // form encoding writes spaces as '+'; QUrlQuery decodes %XX (UTF-8) itself
    const QUrlQuery uq{ QString::fromLatin1(QByteArray(query).replace('+', "%20")) };
    const QString k = uq.queryItemValue("k", QUrl::FullyDecoded);
    const bool owner = !ownerToken.isEmpty() && k == ownerToken;
    if (!owner && (custToken.isEmpty() || k != custToken)) {
        reply(s, 403, "text/plain; charset=utf-8", "Forbidden");
        return;
    }
    QString ip = s->peerAddress().toString();
    if (ip.startsWith("::ffff:"))
        ip = ip.mid(7);

    if (path == "/") {
        QFile f(":/phone.html");
        f.open(QIODevice::ReadOnly);
        reply(s, 200, "text/html; charset=utf-8", f.readAll());
        return;
    }
    if (!path.startsWith("/api/")) {
        reply(s, 404, "text/plain", "Not found");
        return;
    }
    // the arguments may come in the address or in the body (GET / POST)
    const QUrlQuery args{ QString::fromLatin1(QByteArray(query + '&' + body).replace('+', "%20")) };
    QPointer<QTcpSocket> sock(s);
    api(path, args, ip, owner, [this, sock](const QJsonObject &o) {
        if (sock)
            replyJson(sock, o);
    });
}

// One API for both ways in: the Wi-Fi page (HTTP, above) and the internet page (MQTT, below).
// client = who asks (an IP, or "m:<phone id>"), owner = the owner's QR (token or signed message).
void SongRequestServer::api(const QString &path, const QUrlQuery &args, const QString &client, bool owner, Done done)
{
    auto arg = [&args](const char *name) { return args.queryItemValue(QString::fromLatin1(name), QUrl::FullyDecoded); };
    auto has = [&args](const char *name) { return args.hasQueryItem(QString::fromLatin1(name)); };

    if (path == "/api/state") {
        done(stateFor(client, owner));
        return;
    }
    if (path == "/api/search") {
        const QString text = arg("q").trimmed().left(80);
        if (arg("src") == "yt") {
            searchYouTube(text, done);
            return;
        }
        done(QJsonObject{ { "items", searchLibrary ? searchLibrary(text) : QJsonArray() } });
        return;
    }
    if (path == "/api/request") {
        Request r;
        r.key = arg("key").left(400);
        r.title = arg("title").left(200);
        r.artist = arg("artist").left(120);
        r.who = arg("who").left(30);
        r.seconds = arg("seconds").toInt();
        if (!(r.key.startsWith("L:") || r.key.startsWith("Y:")) || r.title.isEmpty()) {
            done(QJsonObject{ { "ok", false }, { "msg", QString::fromUtf8("ข้อมูลเพลงไม่ถูกต้อง") } });
            return;
        }
        int waiting = 0;
        for (const Request &o : requests)
            if (o.ip == client && o.status == "pending")
                waiting++;
        if (!owner && waiting >= kMaxPendingPerPhone) {
            done(QJsonObject{ { "ok", false }, { "msg", QString::fromUtf8("รอเจ้าของอนุมัติคำขอเดิมก่อนนะครับ") } });
            return;
        }
        r.id = nextId++;
        r.ip = client;
        r.time = clock.elapsed();
        r.status = "pending";
        requests << r;
        while (requests.size() > 300)
            requests.removeFirst();
        emit requestsChanged();
        if (owner || autoOk)
            decide(r.id, true);
        const QString st = requests.last().status;
        done(QJsonObject{ { "ok", true }, { "msg", st == "approved" ? QString::fromUtf8("เข้าคิวแล้ว")
                                                : st == "rejected" ? QString::fromUtf8("เพิ่มเพลงไม่สำเร็จ")
                                                : QString::fromUtf8("ส่งคำขอแล้ว รอเจ้าของอนุมัติ") } });
        return;
    }
    if (path == "/api/cheer") {
        const int e = has("e") ? arg("e").toInt() : -1;
        const int snd = has("s") ? arg("s").toInt() : -1;
        const bool okE = cheerEmojiOn && e >= 0 && e < cheerEmojis().size();
        const bool okS = cheerSoundOn && snd >= 0 && snd < cheerSounds().size();
        if (!okE && !okS) {
            done(QJsonObject{ { "ok", false }, { "msg", QString::fromUtf8("เจ้าของปิดการเชียร์ไว้") } });
            return;
        }
        const qint64 now = clock.elapsed();
        if (!owner && lastCheer.contains(client) && now - lastCheer.value(client) < kCheerGapMs) {
            done(QJsonObject{ { "ok", false } });        // too fast: dropped without a word
            return;
        }
        if (lastCheer.size() > 500)
            lastCheer.clear();
        lastCheer[client] = now;
        emit cheer(okE ? e : -1, okS ? snd : -1, arg("who").trimmed().left(24));
        done(QJsonObject{ { "ok", true } });
        return;
    }
    if (owner && path == "/api/cheercfg") {
        if (has("e"))
            cheerEmojiOn = arg("e") == "1";
        if (has("s"))
            cheerSoundOn = arg("s") == "1";
        if (cheerSwitched)
            cheerSwitched();
        done(QJsonObject{ { "ok", true } });
        return;
    }
    if (owner && path == "/api/decide") {
        decide(arg("id").toInt(), arg("ok") == "1");
        done(QJsonObject{ { "ok", true } });
        return;
    }
    if (owner && path == "/api/ctl") {
        const QString cmd = arg("do");
        done(control && !cmd.isEmpty() ? control(cmd, arg("v").toInt(), arg("t").left(200)) : QJsonObject{ { "ok", false } });
        return;
    }
    if (owner && path == "/api/auto") {
        setAutoApprove(arg("on") == "1");
        done(QJsonObject{ { "ok", true } });
        return;
    }
    done(QJsonObject{ { "ok", false } });
}

// ---- over the internet ---------------------------------------------------------------------------
// The player and the phones meet on a public MQTT broker. Phones publish to <topic>/u, the player
// answers on <topic>/d/<phone id>. Every message is sealed with the room's AES key (RoomCrypto.h):
//   up:   {c: phone id, n: number (grows), p: "/api/...", q: "a=1&b=2", s: owner signature or none}
//   down: {n, r: the API reply}

bool SongRequestServer::startOnline(const QString &roomKey, const QString &adminKey, const QString &broker)
{
    stopOnline();
    if (roomKey.isEmpty())
        return false;
    room = roomKey;
    admin = adminKey;
    topic = RoomCrypto::topicFor(room);
    aesKey = RoomCrypto::aesKeyFor(room);
    const int colon = broker.lastIndexOf(':');
    const QString host = colon > 0 ? broker.left(colon) : broker;
    const quint16 port = colon > 0 ? quint16(broker.mid(colon + 1).toUInt()) : 1883;
    mq = new MqttLink(this);
    mq->onMessage = [this](const QString &t, const QByteArray &p) { onMqtt(t, p); };
    mq->onStateChanged = [this]() { emit onlineChanged(); };
    mq->start(host, port ? port : 1883, topic + "/u");
    emit onlineChanged();
    return true;
}

void SongRequestServer::stopOnline()
{
    if (mq) {
        mq->stop();
        mq->deleteLater();
        mq = nullptr;
        emit onlineChanged();
    }
}

QString SongRequestServer::onlineUrl(const QString &page, const QString &wsBroker, bool owner) const
{
    if (room.isEmpty())
        return QString();
    QString u = page + "#r=" + room;
    if (owner)
        u += "&a=" + admin;
    if (!wsBroker.isEmpty() && wsBroker != defaultWsBroker())
        u += "&b=" + QString::fromLatin1(QUrl::toPercentEncoding(wsBroker));
    return u;
}

void SongRequestServer::onMqtt(const QString &t, const QByteArray &payload)
{
    if (t != topic + "/u")
        return;
    const QByteArray plain = RoomCrypto::open(aesKey, payload);
    if (plain.isEmpty())
        return;
    const QJsonObject m = QJsonDocument::fromJson(plain).object();
    const QString c = m.value("c").toString();
    static const QRegularExpression idRx("^[A-Za-z0-9]{6,40}$");
    if (!idRx.match(c).hasMatch())
        return;
    const qint64 n = qint64(m.value("n").toDouble());
    const QString p = m.value("p").toString().left(40);
    const QString qs = m.value("q").toString().left(kMaxRequest);
    const QString sig = m.value("s").toString();
    bool owner = false;
    if (!sig.isEmpty() && !admin.isEmpty() && n > lastSeq.value(c, 0)
        && sig == RoomCrypto::signHex(admin, (c + '|' + QString::number(n) + '|' + p + '|' + qs).toUtf8())) {
        owner = true;
        lastSeq[c] = n;                 // a copied message cannot be played again
    }
    const QUrlQuery args{ QString(qs).replace('+', "%20") };
    QPointer<MqttLink> link(mq);
    const QString down = topic + "/d/" + c;
    const QByteArray key = aesKey;
    api(p, args, "m:" + c, owner, [link, down, key, n](const QJsonObject &o) {
        if (!link)
            return;
        const QJsonObject r{ { "n", double(n) }, { "r", o } };
        link->publish(down, RoomCrypto::seal(key, QJsonDocument(r).toJson(QJsonDocument::Compact)));
    });
}

// YouTube search with yt-dlp (the same helper as the YouTube search of the player)
void SongRequestServer::searchYouTube(const QString &text, Done done)
{
    if (YtTools::ytdlpPath().isEmpty()) {
        done(QJsonObject{ { "items", QJsonArray() },
                          { "msg", QString::fromUtf8("ยังค้นจาก YouTube ไม่ได้ (เจ้าของต้องเปิดค้นหา YouTube ในโปรแกรมครั้งแรกก่อน)") } });
        return;
    }
    QString q = text;
    if (!q.contains(QString::fromUtf8("คาราโอเกะ")) && !q.contains("karaoke", Qt::CaseInsensitive))
        q += QString::fromUtf8(" คาราโอเกะ");
    QProcess *p = new QProcess(this);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("PYTHONIOENCODING", "utf-8");
    env.insert("PYTHONUTF8", "1");
    p->setProcessEnvironment(env);
    connect(p, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this, [p, done](int, QProcess::ExitStatus) {
        const QJsonArray entries = QJsonDocument::fromJson(p->readAllStandardOutput()).object().value("entries").toArray();
        p->deleteLater();
        QJsonArray items;
        for (const QJsonValue &v : entries) {
            const QJsonObject o = v.toObject();
            const QString id = o.value("id").toString();
            if (id.length() != 11)
                continue;
            QString ch = o.value("channel").toString();
            if (ch.isEmpty())
                ch = o.value("uploader").toString();
            items.append(QJsonObject{ { "key", "Y:" + id }, { "title", o.value("title").toString() },
                                      { "artist", ch }, { "seconds", int(o.value("duration").toDouble()) } });
        }
        done(QJsonObject{ { "items", items } });
    });
    p->start(YtTools::ytdlpPath(), { "--flat-playlist", "-J", "--no-warnings", "ytsearch15:" + q });
}
