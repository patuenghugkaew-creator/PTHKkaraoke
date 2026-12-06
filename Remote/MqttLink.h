#ifndef MQTTLINK_H
#define MQTTLINK_H

// A small MQTT 3.1.1 client (QoS 0 only) for song requests over the internet: the player keeps one
// connection to a public broker, subscribes to one topic and publishes replies. The messages are
// sealed by the caller (Remote/RoomCrypto.h), so a plain TCP connection is enough. Reconnects by
// itself (3 s, then up to 30 s apart). Header-only, no Q_OBJECT.

#include <QByteArray>
#include <QElapsedTimer>
#include <QObject>
#include <QRandomGenerator>
#include <QString>
#include <QTcpSocket>
#include <QTimer>
#include <functional>

class MqttLink : public QObject
{
public:
    std::function<void(const QString &topic, const QByteArray &payload)> onMessage;
    std::function<void()> onStateChanged;

    explicit MqttLink(QObject *parent = nullptr) : QObject(parent)
    {
        QObject::connect(&sock, &QTcpSocket::connected, this, [this]() { sendConnect(); });
        QObject::connect(&sock, &QTcpSocket::readyRead, this, [this]() { readAll(); });
        QObject::connect(&sock, &QTcpSocket::disconnected, this, [this]() { lost(); });
        QObject::connect(&sock, QOverload<QAbstractSocket::SocketError>::of(&QAbstractSocket::error), this,
                         [this](QAbstractSocket::SocketError) { lost(); });
        retry.setSingleShot(true);
        QObject::connect(&retry, &QTimer::timeout, this, [this]() { dial(); });
        ping.setInterval(25000);
        QObject::connect(&ping, &QTimer::timeout, this, [this]() {
            if (heard.elapsed() > 80000) {      // the broker went quiet: start again
                sock.abort();
                lost();
                return;
            }
            sock.write(QByteArray("\xC0\x00", 2));      // PINGREQ
        });
    }

    void start(const QString &h, quint16 p, const QString &subscribeTo)
    {
        stop();
        host = h;
        port = p;
        topic = subscribeTo;
        wanted = true;
        backoff = 3000;
        dial();
    }

    void stop()
    {
        wanted = false;
        retry.stop();
        ping.stop();
        if (sock.state() != QAbstractSocket::UnconnectedState) {
            if (up)
                sock.write(QByteArray("\xE0\x00", 2));  // DISCONNECT
            sock.disconnectFromHost();
            sock.abort();
        }
        setUp(false);
    }

    bool isUp() const { return up; }
    bool isWanted() const { return wanted; }

    void publish(const QString &t, const QByteArray &payload)
    {
        if (!up)
            return;
        QByteArray body = str(t.toUtf8()) + payload;
        sock.write(packet(0x30, body));
    }

private:
    static QByteArray str(const QByteArray &s)
    {
        QByteArray b;
        b.append(char(s.size() >> 8)).append(char(s.size() & 0xFF)).append(s);
        return b;
    }
    static QByteArray packet(quint8 head, const QByteArray &body)
    {
        QByteArray p(1, char(head));
        int len = body.size();
        do {
            quint8 d = len % 128;
            len /= 128;
            if (len > 0)
                d |= 0x80;
            p.append(char(d));
        } while (len > 0);
        return p + body;
    }

    void dial()
    {
        if (!wanted)
            return;
        buf.clear();
        quiet = true;                   // dropping the old socket is not a loss to retry for
        sock.abort();
        quiet = false;
        sock.connectToHost(host, port);
    }

    void sendConnect()
    {
        QString id = QStringLiteral("pthk-");
        for (int i = 0; i < 12; i++)
            id += QChar('a' + QRandomGenerator::global()->bounded(26));
        QByteArray body = str("MQTT");
        body.append(char(4));           // protocol level 3.1.1
        body.append(char(0x02));        // clean session
        body.append(char(0)).append(char(60));          // keep alive 60 s
        body += str(id.toLatin1());
        sock.write(packet(0x10, body));
        heard.start();
    }

    void readAll()
    {
        heard.start();
        buf += sock.readAll();
        for (;;) {
            if (buf.size() < 2)
                return;
            int len = 0, mul = 1, i = 1;
            for (;; i++) {
                if (i >= buf.size() || i > 4)
                    return;                     // the length is not all here yet
                const quint8 d = quint8(buf[i]);
                len += (d & 0x7F) * mul;
                mul *= 128;
                if (!(d & 0x80))
                    break;
            }
            const int start = i + 1;
            if (buf.size() < start + len)
                return;
            const quint8 head = quint8(buf[0]);
            const QByteArray body = buf.mid(start, len);
            buf.remove(0, start + len);
            handle(head, body);
        }
    }

    void handle(quint8 head, const QByteArray &body)
    {
        switch (head >> 4) {
        case 2:                                 // CONNACK
            if (body.size() >= 2 && body[1] == 0) {
                QByteArray sub;
                sub.append(char(0)).append(char(1));    // packet id 1
                sub += str(topic.toUtf8());
                sub.append(char(0));                    // QoS 0
                sock.write(packet(0x82, sub));
                backoff = 3000;
                ping.start();
                setUp(true);
            } else {
                sock.abort();
                lost();
            }
            break;
        case 3: {                               // PUBLISH
            if (body.size() < 2)
                return;
            const int tl = (quint8(body[0]) << 8) | quint8(body[1]);
            int at = 2 + tl;
            if ((head >> 1) & 3)                // QoS 1/2 carries a packet id (we never ask for it)
                at += 2;
            if (at > body.size())
                return;
            if (onMessage)
                onMessage(QString::fromUtf8(body.mid(2, tl)), body.mid(at));
            break;
        }
        default:                                // SUBACK, PINGRESP
            break;
        }
    }

    void lost()
    {
        if (quiet)
            return;
        ping.stop();
        setUp(false);
        if (wanted && !retry.isActive()) {
            retry.start(backoff);
            backoff = qMin(backoff * 2, 30000);
        }
    }

    void setUp(bool on)
    {
        if (up == on)
            return;
        up = on;
        if (onStateChanged)
            onStateChanged();
    }

    QTcpSocket sock;
    QTimer retry, ping;
    QElapsedTimer heard;
    QByteArray buf;
    QString host, topic;
    quint16 port = 1883;
    int backoff = 3000;
    bool wanted = false, up = false, quiet = false;
};

#endif // MQTTLINK_H
