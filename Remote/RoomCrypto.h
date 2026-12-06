#ifndef ROOMCRYPTO_H
#define ROOMCRYPTO_H

// Keys and sealing for song requests over the internet (Remote/MqttLink.h). The phones and the
// player meet on a public MQTT broker, so every message is sealed with AES-256-GCM: anyone else on
// the broker sees only noise on a topic named after a hash. The room key (in the QR codes) gives the
// topic and the AES key; the owner's QR also has the admin key, which signs the owner's commands
// (HMAC-SHA256). The phone page does the same with WebCrypto (docs/r/index.html).
// Header-only. AES-GCM from Windows CNG (bcrypt), hashes from QtCore.

#include <QByteArray>
#include <QCryptographicHash>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>
#include <QString>

#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")

namespace RoomCrypto {

// a new random key, URL safe (16 bytes = 22 characters)
inline QString newKey()
{
    QByteArray b(16, 0);
    QRandomGenerator::system()->fillRange(reinterpret_cast<quint32 *>(b.data()), 4);
    return QString::fromLatin1(b.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

inline QByteArray sha256(const QByteArray &d) { return QCryptographicHash::hash(d, QCryptographicHash::Sha256); }

// "pthk/v1/<40 hex>": the same for the player and every phone of the room
inline QString topicFor(const QString &room)
{
    return QStringLiteral("pthk/v1/") + QString::fromLatin1(sha256("pthk-topic|" + room.toUtf8()).toHex().left(40));
}

inline QByteArray aesKeyFor(const QString &room) { return sha256("pthk-enc|" + room.toUtf8()); }

inline QString signHex(const QString &adminKey, const QByteArray &text)
{
    return QString::fromLatin1(QMessageAuthenticationCode::hash(text, adminKey.toUtf8(), QCryptographicHash::Sha256).toHex());
}

// AES-256-GCM. Sealed = 12-byte nonce + ciphertext + 16-byte tag (WebCrypto's layout after the nonce)
inline bool aesGcm(bool encrypt, const QByteArray &key, const QByteArray &nonce, const QByteArray &in,
                   QByteArray *out, QByteArray *tag)
{
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE k = nullptr;
    bool ok = false;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, nullptr, 0) == 0
        && BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_GCM,
                             sizeof(BCRYPT_CHAIN_MODE_GCM), 0) == 0
        && BCryptGenerateSymmetricKey(alg, &k, nullptr, 0, (PUCHAR)key.constData(), ULONG(key.size()), 0) == 0) {
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
        BCRYPT_INIT_AUTH_MODE_INFO(info);
        info.pbNonce = (PUCHAR)nonce.constData();
        info.cbNonce = ULONG(nonce.size());
        info.pbTag = (PUCHAR)tag->data();
        info.cbTag = ULONG(tag->size());
        out->resize(in.size());
        ULONG done = 0;
        const NTSTATUS st = encrypt
            ? BCryptEncrypt(k, (PUCHAR)in.constData(), ULONG(in.size()), &info, nullptr, 0, (PUCHAR)out->data(), ULONG(out->size()), &done, 0)
            : BCryptDecrypt(k, (PUCHAR)in.constData(), ULONG(in.size()), &info, nullptr, 0, (PUCHAR)out->data(), ULONG(out->size()), &done, 0);
        ok = st == 0 && done == ULONG(in.size());
    }
    if (k)
        BCryptDestroyKey(k);
    if (alg)
        BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

inline QByteArray seal(const QByteArray &key, const QByteArray &plain)
{
    QByteArray nonce(12, 0);
    QRandomGenerator::system()->fillRange(reinterpret_cast<quint32 *>(nonce.data()), 3);
    QByteArray cipher, tag(16, 0);
    if (!aesGcm(true, key, nonce, plain, &cipher, &tag))
        return QByteArray();
    return nonce + cipher + tag;
}

// empty when it was not sealed with this key (another room, broken or forged)
inline QByteArray open(const QByteArray &key, const QByteArray &sealed)
{
    if (sealed.size() < 12 + 16)
        return QByteArray();
    QByteArray tag = sealed.right(16), plain;
    if (!aesGcm(false, key, sealed.left(12), sealed.mid(12, sealed.size() - 28), &plain, &tag))
        return QByteArray();
    return plain;
}

} // namespace RoomCrypto

#endif // ROOMCRYPTO_H
