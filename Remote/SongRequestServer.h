#ifndef SONGREQUESTSERVER_H
#define SONGREQUESTSERVER_H

// Song requests from phones in the karaoke room. Customers scan their QR code, search the song
// library or YouTube and ask for a song; the owner approves it (on the PC or on the owner's phone,
// which has its own QR code) before it joins the queue. Separate from the remote control
// (RemoteServer), which gives full control of the program and is for the owner only.

#include <QObject>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include "Remote/MqttLink.h"

#include <QHash>
#include <QUrlQuery>
#include <QList>
#include <QStringList>
#include <QString>
#include <functional>

class SongRequestServer : public QObject
{
    Q_OBJECT

public:
    struct Request {
        int id = 0;
        QString who;            // name the customer typed
        QString ip;
        QString key;            // "L:<songtype>|<path>" (library) or "Y:<video id>"
        QString title, artist;
        int seconds = 0;
        QString status;         // "pending", "approved", "rejected"
        qint64 time = 0;
    };

    // provided by the player
    std::function<QJsonArray(const QString &text)> searchLibrary;   // [{key,title,artist}]
    std::function<QJsonObject()> queueState;                        // {now:{title,artist}, queue:[...]}
    std::function<bool(const Request &)> addToQueue;               // an approved request
    // the owner's phone app: a command (MainWindow::ensureRequestServer lists them) with a number
    // and a text (a queue song's title, to check the queue did not change); an empty command
    // gives the state {playing, paused, vol, key, ...}
    std::function<QJsonObject(const QString &cmd, int value, const QString &text)> control;

    explicit SongRequestServer(QObject *parent = nullptr);
    ~SongRequestServer() override;

    bool start(const QString &ip);      // tries port 8780.. (10 ports)
    void stop();
    bool isRunning() const { return server.isListening(); }
    QString customerUrl() const;
    QString ownerUrl() const;

    bool autoApprove() const { return autoOk; }
    void setAutoApprove(bool on);
    QList<Request> pending() const;
    void decide(int id, bool approve);

    // ---- cheers from the phones ("เชียร์"): emoji that float up the screen and short sounds
    struct CheerSound { QString emoji, label, fileWords; };
    static QStringList cheerEmojis()
    {
        return QString::fromUtf8("👏 ❤️ 🔥 😂 🎉 🌹 👍 🍻").split(' ');
    }
    static QList<CheerSound> cheerSounds()  // fileWords: found in PTHK's own Sounds\พื้นฐาน
    {
        return { { QString::fromUtf8("👏"), QString::fromUtf8("ปรบมือ"), QString::fromUtf8("ปรบมือเชียร์") },
                 { QString::fromUtf8("🥁"), QString::fromUtf8("กลองรัว"), QString::fromUtf8("กลองรัว") },
                 { QString::fromUtf8("🎺"), QString::fromUtf8("แตรเชียร์"), QString::fromUtf8("แตรเชียร์") },
                 { QString::fromUtf8("😆"), QString::fromUtf8("ตบมุก"), QString::fromUtf8("ตบมุก") } };
    }
    // ---- over the internet: phones on any network (mobile data too) reach the player through a
    // public MQTT broker; the page is on GitHub Pages (docs/r/index.html, the same page as on Wi-Fi)
    static QString defaultBroker() { return QStringLiteral("broker.emqx.io:1883"); }
    static QString defaultWsBroker() { return QStringLiteral("wss://broker.emqx.io:8084/mqtt"); }
    static QString defaultPage() { return QStringLiteral("https://patuenghugkaew-creator.github.io/PTHKkaraoke/r/"); }
    bool startOnline(const QString &roomKey, const QString &adminKey, const QString &broker);
    void stopOnline();
    bool isOnline() const { return mq != nullptr; }
    bool onlineUp() const { return mq && mq->isUp(); }
    QString onlineUrl(const QString &page, const QString &wsBroker, bool owner) const;

    bool cheerEmojiOn = true, cheerSoundOn = true;
    std::function<void()> cheerSwitched;    // the owner switched them on the owner's phone

signals:
    void requestsChanged();             // new request / decided
    void cheer(int emoji, int sound, const QString &who);
    void onlineChanged();               // the broker connection came up / went down   // an index of cheerEmojis() or cheerSounds(), the other -1

private:
    void onNewConnection();
    void onReadyRead(QTcpSocket *s);
    void handle(QTcpSocket *s, const QByteArray &method, const QString &path,
                const QByteArray &query, const QByteArray &body);
    void reply(QTcpSocket *s, int code, const QByteArray &contentType, const QByteArray &body);
    void replyJson(QTcpSocket *s, const QJsonObject &o);
    using Done = std::function<void(const QJsonObject &)>;
    void api(const QString &path, const QUrlQuery &args, const QString &client, bool owner, Done done);
    void searchYouTube(const QString &text, Done done);
    QJsonObject stateFor(const QString &client, bool owner) const;
    void onMqtt(const QString &topic, const QByteArray &payload);

    QTcpServer server;
    QString ipText, custToken, ownerToken;
    QList<Request> requests;
    int nextId = 1;
    bool autoOk = false;
    QElapsedTimer clock;
    QHash<QString, qint64> lastCheer;
    MqttLink *mq = nullptr;
    QString room, admin, topic;
    QByteArray aesKey;
    QHash<QString, qint64> lastSeq;     // the owner's phones: last signed message number   // per phone (IP): no more than one cheer in kCheerGapMs
};

#endif // SONGREQUESTSERVER_H
