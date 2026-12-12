#include <QSqlError>
#include <QTextCodec>
#include "PTHKCore.h"
#include "SongDatabase.h"
#include "SongFuzzy.h"
#include "SongFormats.h"

#include "Midi/MidiFile.h"
#include "Midi/HNKFile.h"
#include "Config.h"
#include "Utils.h"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

// the song database on a network share (a mapped drive or \\server\share)
static bool onNetworkShare(const QString &file)
{
    const QString p = QDir::toNativeSeparators(QFileInfo(file).absoluteFilePath());
    if (p.startsWith("\\\\"))
        return true;
#ifdef _WIN32
    const QString root = p.left(3);             // "E:\\"
    return GetDriveTypeW(reinterpret_cast<LPCWSTR>(root.utf16())) == DRIVE_REMOTE;
#else
    return false;
#endif
}

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QSqlQuery>
#include <QRandomGenerator>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <QLocale>
#include <QHash>
#include <QCollator>
#include <QSet>
#include <QFileInfo>
#include <QTextStream>

void setSong(Song *s, QSqlQuery *qry);


SongDatabase::SongDatabase()
{
    song = new Song();
    searchType = SearchType::ByAll;

    bool hasDb = false;

    if (QFile::exists(Config::DATABASE_FILE_PATH)) {
        hasDb = true;
    } else {
        QDir dir(Config::DATABASE_DIR_PATH);
        if (!dir.exists())
            dir.mkpath(Config::DATABASE_DIR_PATH);
    }

    db = QSqlDatabase::addDatabase("QSQLITE");
    // Share fillCache pages with the lyrics reader, not Qt objects or connections.
    db.setConnectOptions("QSQLITE_ENABLE_SHARED_CACHE");
    db.setDatabaseName(Config::DATABASE_FILE_PATH);

    if (db.open()) {
        // Each write (a song's remembered loudness / key) waited for the disk: ~150 ms a commit on a
        // USB hard disk, two at a song change (2026-12-12). WAL with NORMAL: a commit only appends to
        // the -wal file (0.1 ms); a crash or a pulled drive keeps the database whole (its last
        // changes may be lost). Not on a network share: WAL needs memory shared through the -shm file.
        if (!onNetworkShare(Config::DATABASE_FILE_PATH)) {
            QSqlQuery wal(db);
            wal.exec("PRAGMA journal_mode=WAL");
            wal.exec("PRAGMA synchronous=NORMAL");
            wal.exec("PRAGMA journal_size_limit=67108864");    // a library scan leaves no huge -wal file
        }

        if (hasDb == false) {
            QString sql =
                    "CREATE TABLE songs ("
                        "id       TEXT    COLLATE NOCASE,"
                        "name     TEXT    COLLATE NOCASE,"
                        "artist   TEXT    COLLATE NOCASE,"
                        "keyname  TEXT,"
                        "tempo    INTEGER,"
                        "songtype TEXT,"
                        "lyrics   TEXT,"
                        "path     TEXT"
                    ")";

            QSqlQuery query(db);
            query.exec(sql);
            query.finish();
            query.clear();

            sql = "CREATE TABLE IF NOT EXISTS miscellaneous ("
                    "name TEXT,"
                    "value_str TEXT,"
                    "value_num INTEGER"
                  ")";

            query.exec(sql);
            query.finish();
            query.clear();

            createIndex();
        }
        db.close();
    }

    db.open();
    createListTables();
}

void SongDatabase::createListTables()
{
    if (!db.isOpen())
        return;

    QSqlQuery q(db);
    q.exec("CREATE TABLE IF NOT EXISTS favorites ("
           "songtype TEXT, path TEXT, added INTEGER, PRIMARY KEY (songtype, path))");
    q.exec("CREATE TABLE IF NOT EXISTS history ("
           "songtype TEXT, path TEXT, played INTEGER)");
    q.exec("CREATE INDEX IF NOT EXISTS history_idx ON history(songtype, path)");
    q.exec("CREATE INDEX IF NOT EXISTS type_path_idx ON songs(songtype, path)");
    q.exec("CREATE TABLE IF NOT EXISTS song_prefs ("
           "songtype TEXT, path TEXT, transpose INTEGER DEFAULT 0, bpm_speed INTEGER DEFAULT 0,"
           " loudness REAL, gain_db REAL DEFAULT 0,"
           " PRIMARY KEY (songtype, path))");
    // tables made before the loudness columns (an error here = the column is there already)
    q.exec("ALTER TABLE song_prefs ADD COLUMN loudness REAL");
    q.exec("ALTER TABLE song_prefs ADD COLUMN gain_db REAL DEFAULT 0");
    q.finish();
}

bool SongDatabase::songPrefs(const QString &type, const QString &path, int *transpose, int *bpmSpeed)
{
    if (!db.isOpen() || path.isEmpty())
        return false;
    QSqlQuery q(db);
    q.prepare("SELECT transpose, bpm_speed FROM song_prefs WHERE songtype = ? AND path = ?");
    q.bindValue(0, type);
    q.bindValue(1, path);
    const bool found = q.exec() && q.next();
    if (found) {
        if (transpose) *transpose = q.value(0).toInt();
        if (bpmSpeed) *bpmSpeed = q.value(1).toInt();
    }
    q.finish();
    return found;
}

// One column of a song's row (made when missing); the others are kept. A row with nothing left
// to remember (key 0, speed 0, gain 0, no loudness) is removed.
// `column` is one of the fixed names below, never user text.
static void writeSongPref(QSqlDatabase &db, const QString &type, const QString &path,
                          const char *column, const QVariant &value)
{
    QSqlQuery q(db);
    q.prepare("INSERT OR IGNORE INTO song_prefs (songtype, path) VALUES (?, ?)");
    q.bindValue(0, type);
    q.bindValue(1, path);
    q.exec();
    q.prepare(QString("UPDATE song_prefs SET %1 = ? WHERE songtype = ? AND path = ?").arg(QLatin1String(column)));
    q.bindValue(0, value);
    q.bindValue(1, type);
    q.bindValue(2, path);
    q.exec();
    q.prepare("DELETE FROM song_prefs WHERE songtype = ? AND path = ? AND IFNULL(transpose, 0) = 0"
              " AND IFNULL(bpm_speed, 0) = 0 AND IFNULL(gain_db, 0) = 0 AND loudness IS NULL");
    q.bindValue(0, type);
    q.bindValue(1, path);
    q.exec();
    q.finish();
}

void SongDatabase::rememberSongKey(const QString &type, const QString &path, int transpose)
{
    if (!db.isOpen() || path.isEmpty())
        return;
    int t = 0;
    songPrefs(type, path, &t, nullptr);
    if (t != transpose)
        writeSongPref(db, type, path, "transpose", transpose);
}

void SongDatabase::rememberSongSpeed(const QString &type, const QString &path, int bpmSpeed)
{
    if (!db.isOpen() || path.isEmpty())
        return;
    int sp = 0;
    songPrefs(type, path, nullptr, &sp);
    if (sp != bpmSpeed)
        writeSongPref(db, type, path, "bpm_speed", bpmSpeed);
}

bool SongDatabase::songLevel(const QString &type, const QString &path, double *loudness, double *gainDb)
{
    if (loudness) *loudness = std::nan("");
    if (gainDb) *gainDb = 0.0;
    if (!db.isOpen() || path.isEmpty())
        return false;
    QSqlQuery q(db);
    q.prepare("SELECT loudness, gain_db FROM song_prefs WHERE songtype = ? AND path = ?");
    q.bindValue(0, type);
    q.bindValue(1, path);
    const bool found = q.exec() && q.next();
    if (found) {
        if (loudness && !q.value(0).isNull()) *loudness = q.value(0).toDouble();
        if (gainDb) *gainDb = q.value(1).toDouble();
    }
    q.finish();
    return found;
}

void SongDatabase::rememberSongLoudness(const QString &type, const QString &path, double lufs)
{
    if (!db.isOpen() || path.isEmpty())
        return;
    typicalCache.clear();
    writeSongPref(db, type, path, "loudness", std::round(lufs * 10.0) / 10.0);
}

void SongDatabase::rememberSongGain(const QString &type, const QString &path, double gainDb)
{
    if (!db.isOpen() || path.isEmpty())
        return;
    writeSongPref(db, type, path, "gain_db", gainDb);
}

double SongDatabase::typicalLoudness(const QStringList &types)
{
    if (!db.isOpen() || types.isEmpty())
        return std::nan("");
    const auto key = types.join(QChar(0));
    auto hit = typicalCache.constFind(key);
    if (hit != typicalCache.constEnd()) return hit.value();
    QStringList marks;
    for (int i = 0; i < types.size(); i++)
        marks << "?";
    QSqlQuery q(db);
    q.prepare("SELECT loudness FROM song_prefs WHERE loudness IS NOT NULL AND songtype IN (" + marks.join(',') + ")");
    for (int i = 0; i < types.size(); i++)
        q.bindValue(i, types[i]);
    QVector<double> v;
    if (q.exec())
        while (q.next())
            v << q.value(0).toDouble();
    q.finish();
    if (q.lastError().isValid()) return std::nan("");
    std::sort(v.begin(), v.end());
    const double median = v.size() < 3 ? std::nan("") : v[v.size() / 2];
    typicalCache.insert(key, median);
    return median;
}

void SongDatabase::removeSongFile(const QString &type, const QString &path)
{
    QSqlQuery q(db);
    q.prepare("DELETE FROM songs WHERE songtype = ? AND path = ?");
    q.bindValue(0, type);
    q.bindValue(1, path);
    q.exec();
    q.finish();
}

QString SongDatabase::songIdFor(const QString &type, const QString &path)
{
    QSqlQuery q(db);
    q.prepare("SELECT id, name FROM songs WHERE songtype = ? AND path = ?");
    q.bindValue(0, type);
    q.bindValue(1, path);
    QString id;
    if (q.exec() && q.next())
        id = q.value(0).toString() == "-------" ? q.value(1).toString() : q.value(0).toString();
    q.finish();
    return id;
}

void SongDatabase::addHistory(Song *s)
{
    if (!db.isOpen() || s->path().isEmpty())
        return;

    QSqlQuery q(db);
    q.prepare("INSERT INTO history VALUES (?, ?, ?)");
    q.bindValue(0, s->songType());
    q.bindValue(1, s->path());
    q.bindValue(2, QDateTime::currentSecsSinceEpoch());
    q.exec();
    q.finish();
}

bool SongDatabase::isFavorite(Song *s)
{
    QSqlQuery q(db);
    q.prepare("SELECT 1 FROM favorites WHERE songtype = ? AND path = ?");
    q.bindValue(0, s->songType());
    q.bindValue(1, s->path());
    bool fav = q.exec() && q.next();
    q.finish();
    return fav;
}

bool SongDatabase::toggleFavorite(Song *s)
{
    if (!db.isOpen() || s->path().isEmpty())
        return false;

    bool fav = isFavorite(s);
    QSqlQuery q(db);
    if (fav) {
        q.prepare("DELETE FROM favorites WHERE songtype = ? AND path = ?");
    } else {
        q.prepare("INSERT INTO favorites VALUES (?, ?, ?)");
        q.bindValue(2, QDateTime::currentSecsSinceEpoch());
    }
    q.bindValue(0, s->songType());
    q.bindValue(1, s->path());
    q.exec();
    q.finish();
    return !fav;
}

void SongDatabase::removeFromList(ListKind kind, Song s)
{
    if (!db.isOpen() || s.path().isEmpty())
        return;

    QSqlQuery q(db);
    if (kind == ListKind::Favorites) {
        q.prepare("DELETE FROM favorites WHERE songtype = ? AND path = ?");
    } else {
        q.prepare("DELETE FROM history WHERE songtype = ? AND path = ?");
    }
    q.bindValue(0, s.songType());
    q.bindValue(1, s.path());
    q.exec();
    q.finish();
}

void SongDatabase::clearList(ListKind kind)
{
    if (!db.isOpen())
        return;

    QSqlQuery q(db);
    if (kind == ListKind::Favorites) {
        q.exec("DELETE FROM favorites");
    } else {
        q.exec("DELETE FROM history");
    }
    q.finish();
}

QList<Song> SongDatabase::songList(ListKind kind, int limit)
{
    QString sql;
    switch (kind) {
    case ListKind::Favorites:
        sql = "SELECT s.* FROM favorites f JOIN songs s ON s.songtype = f.songtype AND s.path = f.path "
              "ORDER BY f.added DESC LIMIT ?";
        break;
    case ListKind::History:
        sql = "SELECT s.* FROM (SELECT songtype, path, MAX(played) AS p FROM history GROUP BY songtype, path) h "
              "JOIN songs s ON s.songtype = h.songtype AND s.path = h.path ORDER BY h.p DESC LIMIT ?";
        break;
    case ListKind::Top:
        sql = "SELECT s.* FROM (SELECT songtype, path, COUNT(*) AS c FROM history GROUP BY songtype, path) h "
              "JOIN songs s ON s.songtype = h.songtype AND s.path = h.path ORDER BY h.c DESC LIMIT ?";
        break;
    }

    QList<Song> list;
    QSqlQuery q(db);
    q.prepare(sql);
    q.bindValue(0, limit);
    if (q.exec()) {
        while (q.next()) {
            Song s;
            setSong(&s, &q);
            list.append(s);
        }
    }
    q.finish();
    return list;
}

bool SongDatabase::randomSong(Song *out)
{
    if (!db.isOpen() || !out)
        return false;
    QSqlQuery q(db);
    if (!q.exec("SELECT MAX(rowid) FROM songs") || !q.next())
        return false;
    const qint64 maxRow = q.value(0).toLongLong();
    q.finish();
    if (maxRow <= 0)
        return false;

    for (int attempt = 0; attempt < 8; ++attempt) {
        // QRandomGenerator: qrand() is never seeded here, so it gave the same songs every start
        const qint64 target = 1 + qint64(QRandomGenerator::global()->generate64() % quint64(maxRow));
        q.prepare("SELECT * FROM songs WHERE rowid >= ? LIMIT 1");
        q.bindValue(0, target);
        if (q.exec() && q.next()) {
            setSong(out, &q);
            q.finish();
            return true;
        }
        q.finish();
    }
    return false;
}

static QVector<SongDatabase::SungSong> readSung(QSqlQuery &q)
{
    QVector<SongDatabase::SungSong> out;
    if (q.exec()) {
        while (q.next()) {
            SongDatabase::SungSong s;
            s.type = q.value(0).toString();
            s.path = q.value(1).toString();
            s.name = q.value(2).toString();
            s.artist = q.value(3).toString();
            s.tempo = q.value(4).toInt();
            s.n = q.value(5).toLongLong();
            out << s;
        }
    }
    q.finish();
    return out;
}

QVector<SongDatabase::SungSong> SongDatabase::sungSince(qint64 from, int limit)
{
    QSqlQuery q(db);
    q.prepare("SELECT h.songtype, h.path, s.name, s.artist, s.tempo, MAX(h.played) AS p FROM history h "
              "JOIN songs s ON s.songtype = h.songtype AND s.path = h.path WHERE h.played >= ? "
              "GROUP BY h.songtype, h.path ORDER BY p DESC LIMIT ?");
    q.bindValue(0, from);
    q.bindValue(1, limit);
    return readSung(q);
}

QVector<SongDatabase::SungSong> SongDatabase::sungAtHour(int hour, bool weekend, int weeks, int limit)
{
    // the hour and the day of the week (0 = Sunday) in local time, by SQLite
    QSqlQuery q(db);
    q.prepare("SELECT h.songtype, h.path, s.name, s.artist, s.tempo, COUNT(*) AS c FROM history h "
              "JOIN songs s ON s.songtype = h.songtype AND s.path = h.path "
              "WHERE h.played >= ? "
              "AND ((CAST(strftime('%H', h.played, 'unixepoch', 'localtime') AS INTEGER) - ? + 24) % 24 <= 1 "
              "  OR (? - CAST(strftime('%H', h.played, 'unixepoch', 'localtime') AS INTEGER) + 24) % 24 <= 1) "
              "AND (strftime('%w', h.played, 'unixepoch', 'localtime') IN ('0', '6')) = ? "
              "GROUP BY h.songtype, h.path ORDER BY c DESC LIMIT ?");
    q.bindValue(0, QDateTime::currentSecsSinceEpoch() - qint64(weeks) * 7 * 24 * 3600);
    q.bindValue(1, hour);
    q.bindValue(2, hour);
    q.bindValue(3, weekend ? 1 : 0);
    q.bindValue(4, limit);
    return readSung(q);
}

QList<Song> SongDatabase::findSongs(const QString &text, int limit)
{
    QList<Song> list;
    const QString t = text.trimmed();
    if (t.isEmpty())
        return list;
    Song byCode;
    if (songByCode(t, &byCode))
        list << byCode;
    QSqlQuery q(db);
    // exact code first, then names / artists starting with the text, then containing it
    q.prepare("SELECT * FROM songs WHERE id = :t OR name LIKE :c OR artist LIKE :c "
              "ORDER BY (id = :t) DESC, (name LIKE :s) DESC, (artist LIKE :s) DESC, name LIMIT :n");
    q.bindValue(":t", t);
    q.bindValue(":c", "%" + t + "%");
    q.bindValue(":s", t + "%");
    q.bindValue(":n", limit);
    if (q.exec()) {
        while (q.next()) {
            Song s;
            setSong(&s, &q);
            list.append(s);
        }
    }
    q.finish();
    return list;
}

bool SongDatabase::songByPath(const QString &type, const QString &path, Song *out)
{
    QSqlQuery q(db);
    q.prepare("SELECT * FROM songs WHERE songtype = ? AND path = ? LIMIT 1");
    q.bindValue(0, type);
    q.bindValue(1, path);
    bool ok = q.exec() && q.next();
    if (ok)
        setSong(out, &q);
    q.finish();
    return ok;
}

// ---- codes by artist ----------------------------------------------------------------------------

static void ensureCodeTables(QSqlDatabase &db)
{
    QSqlQuery q(db);
    q.exec("CREATE TABLE IF NOT EXISTS artist_codes (code INTEGER PRIMARY KEY, songtype TEXT, path TEXT, akey TEXT)");
    q.exec("CREATE INDEX IF NOT EXISTS artist_codes_song ON artist_codes(songtype, path)");
    q.exec("CREATE TABLE IF NOT EXISTS code_blocks (akey TEXT, start INTEGER, size INTEGER)");
}

static QString artistKey(const QString &artist)
{
    const QString a = artist.simplified().toLower();
    return a.isEmpty() ? QString::fromUtf8("ไม่ระบุศิลปิน") : a;
}

SongDatabase::CodeStats SongDatabase::artistCodeStats()
{
    ensureCodeTables(db);
    CodeStats st;
    QSqlQuery q(db);
    if (q.exec("SELECT COUNT(*), COUNT(DISTINCT akey), MIN(code), MAX(code) FROM artist_codes") && q.next()) {
        st.songs = q.value(0).toInt();
        st.artists = q.value(1).toInt();
        st.first = q.value(2).toLongLong();
        st.last = q.value(3).toLongLong();
    }
    return st;
}

SongDatabase::CodeStats SongDatabase::assignArtistCodes(qint64 start, int reserve, bool fresh)
{
    ensureCodeTables(db);
    CodeStats st;
    QSqlQuery q(db);
    beginBatch();
    if (fresh) {
        q.exec("DELETE FROM artist_codes");
        q.exec("DELETE FROM code_blocks");
    }

    // every song of the library: type|path -> (name, artist)
    struct S { QString type, path, name, artist; };
    QHash<QString, S> songs;
    q.exec("SELECT songtype, path, name, artist FROM songs");
    while (q.next()) {
        S s{ q.value(0).toString(), q.value(1).toString(), q.value(2).toString(), q.value(3).toString() };
        songs.insert(s.type + "|" + s.path, s);
    }

    // codes given before; the ones whose song is gone are freed
    QSet<qint64> used;
    QSet<QString> coded;
    QList<qint64> gone;
    q.exec("SELECT code, songtype, path FROM artist_codes");
    while (q.next()) {
        const QString k = q.value(1).toString() + "|" + q.value(2).toString();
        if (songs.contains(k)) {
            used.insert(q.value(0).toLongLong());
            coded.insert(k);
        } else {
            gone << q.value(0).toLongLong();
        }
    }
    QSqlQuery del(db);
    del.prepare("DELETE FROM artist_codes WHERE code = ?");
    for (qint64 c : gone) {
        del.bindValue(0, c);
        del.exec();
    }
    st.removed = gone.size();

    // the runs of codes of every artist
    QHash<QString, QList<QPair<qint64, int>>> blocks;
    qint64 nextFree = start;
    q.exec("SELECT akey, start, size FROM code_blocks ORDER BY start");
    while (q.next()) {
        blocks[q.value(0).toString()] << qMakePair(q.value(1).toLongLong(), q.value(2).toInt());
        nextFree = qMax(nextFree, q.value(1).toLongLong() + q.value(2).toInt());
    }

    // songs without a code, by artist
    QHash<QString, QList<S>> todo;
    QHash<QString, QString> shownName;
    for (auto it = songs.constBegin(); it != songs.constEnd(); ++it)
        if (!coded.contains(it.key())) {
            const QString k = artistKey(it.value().artist);
            todo[k] << it.value();
            if (!shownName.contains(k))
                shownName.insert(k, it.value().artist.simplified());
        }

    QCollator thai(QLocale(QLocale::Thai, QLocale::Thailand));
    thai.setCaseSensitivity(Qt::CaseInsensitive);
    QStringList artists = todo.keys();
    std::sort(artists.begin(), artists.end(), [&](const QString &a, const QString &b) {
        const bool ha = blocks.contains(a), hb = blocks.contains(b);
        if (ha != hb) return ha;                    // artists with codes first (they fill their gaps)
        const QString unknown = artistKey(QString());
        if ((a == unknown) != (b == unknown)) return b == unknown;      // songs without an artist last
        return thai.compare(shownName.value(a), shownName.value(b)) < 0;
    });

    QSqlQuery ins(db), blk(db);
    ins.prepare("INSERT INTO artist_codes (code, songtype, path, akey) VALUES (?, ?, ?, ?)");
    blk.prepare("INSERT INTO code_blocks (akey, start, size) VALUES (?, ?, ?)");
    auto roundUp10 = [](int n) { return (n + 9) / 10 * 10; };
    for (const QString &a : artists) {
        QList<S> list = todo.value(a);
        std::sort(list.begin(), list.end(), [&](const S &x, const S &y) { return thai.compare(x.name, y.name) < 0; });
        // free numbers in this artist's runs first (the spare numbers kept for new songs)
        QList<qint64> free;
        for (const auto &b : blocks.value(a))
            for (qint64 c = b.first; c < b.first + b.second && free.size() < list.size(); c++)
                if (!used.contains(c))
                    free << c;
        if (free.size() < list.size()) {            // a new run (new artist, or the old run is full)
            const int need = list.size() - free.size();
            const int size = roundUp10(need + reserve);
            for (int i = 0; i < need; i++)
                free << nextFree + i;
            blk.bindValue(0, a);
            blk.bindValue(1, nextFree);
            blk.bindValue(2, size);
            blk.exec();
            blocks[a] << qMakePair(nextFree, size);
            nextFree += size;
        }
        for (int i = 0; i < list.size(); i++) {
            ins.bindValue(0, free[i]);
            ins.bindValue(1, list[i].type);
            ins.bindValue(2, list[i].path);
            ins.bindValue(3, a);
            if (ins.exec()) {
                used.insert(free[i]);
                st.added++;
            }
        }
    }
    endBatch();

    const CodeStats now = artistCodeStats();
    st.songs = now.songs;
    st.artists = now.artists;
    st.first = now.first;
    st.last = now.last;
    return st;
}

bool SongDatabase::songByCode(const QString &code, Song *out)
{
    const QString c = code.trimmed();
    if (c.length() != 7)
        return false;
    bool ok = false;
    const qint64 n = c.toLongLong(&ok);
    if (!ok)
        return false;
    ensureCodeTables(db);
    QSqlQuery q(db);
    q.prepare("SELECT s.* FROM artist_codes c JOIN songs s ON s.songtype = c.songtype AND s.path = c.path WHERE c.code = ? LIMIT 1");
    q.bindValue(0, n);
    ok = q.exec() && q.next();
    if (ok)
        setSong(out, &q);
    q.finish();
    return ok;
}

QString SongDatabase::codeOf(const QString &type, const QString &path)
{
    ensureCodeTables(db);
    QSqlQuery q(db);
    q.prepare("SELECT code FROM artist_codes WHERE songtype = ? AND path = ? LIMIT 1");
    q.bindValue(0, type);
    q.bindValue(1, path);
    return (q.exec() && q.next()) ? q.value(0).toString() : QString();
}

bool SongDatabase::exportSongBook(const QString &file)
{
    ensureCodeTables(db);
    QFile f(file);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    auto cell = [](QString v) {
        v.replace('"', "\"\"");
        return "\"" + v + "\"";
    };
    QByteArray out = "\xEF\xBB\xBF";                // UTF-8 BOM: Excel shows the Thai text
    out += QString::fromUtf8("รหัส,ศิลปิน,ชื่อเพลง,รหัสเดิม,ชนิด\r\n").toUtf8();
    QSqlQuery q(db);
    q.exec("SELECT c.code, s.artist, s.name, s.id, s.songtype FROM artist_codes c "
           "JOIN songs s ON s.songtype = c.songtype AND s.path = c.path ORDER BY c.code");
    while (q.next())
        out += (q.value(0).toString() + "," + cell(q.value(1).toString()) + "," + cell(q.value(2).toString()) + ","
                + cell(q.value(3).toString()) + "," + q.value(4).toString() + "\r\n").toUtf8();
    f.write(out);
    return true;
}

QString SongDatabase::kedmaneeToThai(const QString &s)
{
    static const QString eng = QString::fromUtf8(
        "1234567890-=qwertyuiop[]\\asdfghjkl;'zxcvbnm,./"
        "!@#$%^&*()_+QWERTYUIOP{}|ASDFGHJKL:\"ZXCVBNM<>?");
    static const QString tha = QString::fromUtf8(
        "ๅ/-ภถุึคตจขชๆไำพะัีรนยบลฃฟหกดเ้่าสวงผปแอิืทมใฝ"
        "+๑๒๓๔ู฿๕๖๗๘๙๐\"ฎฑธํ๊ณฯญฐ,ฅฤฆฏโฌ็๋ษศซ.()ฉฮฺ์?ฒฬฦ");

    QString out;
    for (const QChar &c : s) {
        int i = eng.indexOf(c);
        out += (i >= 0 && i < tha.length()) ? tha[i] : c;
    }
    return out;
}

SongDatabase::~SongDatabase()
{
    delete fuzzy;           // waits for a running index build
    fuzzy = nullptr;
    if (db.isOpen()) {
        db.close();
    }
    delete song;
}

bool SongDatabase::isNewVersion()
{
    QSqlQuery q(db);
    bool rs = q.exec("Select * from miscellaneous");
    q.finish();
    q.clear();

    return rs;
}

void SongDatabase::updateToNewVersion()
{
    QFile file(":/update-database.sql");
    file.open(QIODevice::ReadOnly);

    QTextStream in(&file);
    QString sqlString = in.readAll();

    file.close();

    QSqlQuery q(db);

    QStringList sqlList = sqlString.split(QChar(';'));
    for (const QString &sql : sqlList)
    {
        q.exec(sql);
        q.finish();
        q.clear();
    }

    q.exec("vacuum");
    q.finish();
    q.clear();
}

int SongDatabase::count()
{
    if (!db.isOpen())
        return 0;

    int c = 0;
    QSqlQuery q(db);
    q.exec("SELECT Count(*) FROM songs");
    if (q.next()) {
        c = q.value(0).toInt();
    }
    q.finish();
    q.clear();

    return c;
}

bool SongDatabase::isNCNPath(const QString &dir)
{
    QDir d;
    QString cur = dir + "/Cursor";
    QString lyr = dir + "/Lyrics";
    QString mid = dir + "/Song";

    if (d.exists(cur) && d.exists(lyr) && d.exists(mid)) {
        return true;
    } else {
        return false;
    }
}

QString SongDatabase::getCurFilePath(const QString &midFilePath)
{
    QString cur = midFilePath;

    cur = cur.replace("/Song/", "/Cursor/");

    cur = cur.replace(cur.length()-4, 4, ".CUR");
    if (QFile::exists(cur))
        return cur;

    cur = cur.replace(cur.length()-4, 4, ".cur");
    if (QFile::exists(cur))
        return cur;

    cur = cur.replace(cur.length()-4, 4, ".Cur");
    if (QFile::exists(cur))
        return cur;

    return "";
}

QString SongDatabase::getLyrFilePath(const QString &midFilePath)
{
    QString lyr = midFilePath;

    lyr = lyr.replace("/Song/", "/Lyrics/");

    lyr = lyr.replace(lyr.length()-4, 4, ".LYR");
    if (QFile::exists(lyr))
        return lyr;

    lyr = lyr.replace(lyr.length()-4, 4, ".lyr");
    if (QFile::exists(lyr))
        return lyr;

    lyr = lyr.replace(lyr.length()-4, 4, ".Lyr");
    if (QFile::exists(lyr))
        return lyr;

    return "";
}

bool SongDatabase::setNcnPath(const QString &dir)
{
    if (isNCNPath(dir)) {
        _ncnPath = dir;
        return true;
    } else {
        return false;
    }
}

void SongDatabase::setUpdateType(UpdateType type)
{
    upType = type;
}

bool SongDatabase::insertNCN(const QString &ncnPath, const QString &songId, const QString &midFilePath)
{
    QString id = songId;

    QString curFilePath = getCurFilePath(midFilePath);
    QString lyrFilePath = getLyrFilePath(midFilePath);

    if (curFilePath == "" || lyrFilePath == "")
        return false;

    // Check mid file
    int bpm = MidiFile::firstBpm(midFilePath);
    if (bpm == 0)
        return false;


    // Read .LYR file (TIS-620 or UTF-8): name, artist, key, a spare line, then the lyrics
    QFile file(lyrFilePath);
    if (!file.open(QFile::ReadOnly))
        return false;
    QStringList lines = Utils::decodeThaiText(file.read(4096)).split(QRegExp("\r\n|\n|\r"));
    file.close();
    while (lines.count() < 8)
        lines << "";

    QString name = lines[0].trimmed();
    QString artist = lines[1].trimmed();
    QString key = lines[2].trimmed();
    QString type = "NCN";

    QString lyr = lines[4] + " " + lines[5] + " " + lines[6] + " " + lines[7];

    QString path = midFilePath;
    path = path.replace(ncnPath, "");

    // Insert to database
    QSqlQuery query(db);
    query.prepare("INSERT INTO songs VALUES "
                  "(?, ?, ?, ?, ?, ?, ?, ?);");
    query.bindValue(0, id);
    query.bindValue(1, name);
    query.bindValue(2, artist);
    query.bindValue(3, key);
    query.bindValue(4, bpm);
    query.bindValue(5, type);
    query.bindValue(6, lyr);
    query.bindValue(7, path);

    query.exec();
    query.finish();
    query.clear();

    return true;
}

bool SongDatabase::insertHNK(const QString &hnkPath, const QString &songId, const QString &hnkFilePath)
{
    QString id = songId;

    int bpm = HNKFile::bpm(hnkFilePath);
    if (bpm == 0)
        return false;

    // Read Lyrics
    QByteArray lyrData = HNKFile::lyrData(hnkFilePath);

    QTextStream textStream(&lyrData);
    textStream.setCodec("TIS-620");

    QString name = textStream.readLine();
    QString artist = textStream.readLine();
    QString key = textStream.readLine();
    QString type = "HNK";

    textStream.readLine();

    QString lyr = textStream.readLine() + " ";
    lyr += textStream.readLine() + " ";
    lyr += textStream.readLine() + " ";
    lyr += textStream.readLine();

    QString path = hnkFilePath;
    path = path.replace(hnkPath, "");

    // Insert to database
    QSqlQuery query(db);
    query.prepare("INSERT INTO songs VALUES "
                  "(?, ?, ?, ?, ?, ?, ?, ?);");
    query.bindValue(0, id);
    query.bindValue(1, name);
    query.bindValue(2, artist);
    query.bindValue(3, key);
    query.bindValue(4, bpm);
    query.bindValue(5, type);
    query.bindValue(6, lyr);
    query.bindValue(7, path);

    query.exec();
    query.finish();
    query.clear();

    return true;
}

bool SongDatabase::insertEMK(const QString &basePath, const QString &songId, const QString &emkFilePath)
{
    PTHKCore::EmkSong s = PTHKCore::readEmk(emkFilePath);
    if (!s.valid || s.midData.isEmpty())
        return false;

    QString id = songId;
    if (id.isEmpty())
        id = s.code.isEmpty() ? QFileInfo(emkFilePath).completeBaseName() : s.code;

    QString name = s.title.isEmpty() ? QFileInfo(emkFilePath).completeBaseName() : s.title;
    QString artist = s.artist;
    QString key = s.key;
    int bpm = s.tempo > 0 ? s.tempo : 120;
    QString type = "EMK";

    QTextCodec *tis620 = QTextCodec::codecForName("TIS-620");
    if (!tis620) tis620 = QTextCodec::codecForName("Windows-874");
    QString lyrText = tis620 ? tis620->toUnicode(s.lyrData) : QString::fromLatin1(s.lyrData);
    QStringList lines = lyrText.split(QRegExp("[\r\n]+"), Qt::SkipEmptyParts);
    QString lyrSample;
    for (int j = 0; j < qMin(5, lines.size()); ++j) {
        lyrSample += lines[j] + " ";
    }
    lyrSample = lyrSample.trimmed();

    QString path = emkFilePath;
    path = path.replace(basePath, "");

    QSqlQuery query(db);
    query.prepare("INSERT INTO songs VALUES (?, ?, ?, ?, ?, ?, ?, ?);");
    query.bindValue(0, id);
    query.bindValue(1, name);
    query.bindValue(2, artist);
    query.bindValue(3, key);
    query.bindValue(4, bpm);
    query.bindValue(5, type);
    query.bindValue(6, lyrSample);
    query.bindValue(7, path);

    bool ok = query.exec();
    query.finish();
    query.clear();
    return ok;
}

bool SongDatabase::insertSIB(const QString &basePath, const QString &songId, const QString &sibFilePath)
{
    PTHKCore::SibSong s = PTHKCore::readSib(sibFilePath);
    if (!s.valid || s.midData.isEmpty())
        return false;

    QString id = songId;
    if (id.isEmpty())
        id = s.code.isEmpty() ? QFileInfo(sibFilePath).completeBaseName() : s.code;

    QString name = s.title.isEmpty() ? QFileInfo(sibFilePath).completeBaseName() : s.title;
    QString artist = s.artist;
    QString key = s.key;
    int bpm = s.tempo > 0 ? s.tempo : 120;
    QString type = "SIB";

    QTextCodec *tis620 = QTextCodec::codecForName("TIS-620");
    if (!tis620) tis620 = QTextCodec::codecForName("Windows-874");
    QString lyrText = tis620 ? tis620->toUnicode(s.lyrData) : QString::fromLatin1(s.lyrData);
    QStringList lines = lyrText.split(QRegExp("[\r\n]+"), Qt::SkipEmptyParts);
    QString lyrSample;
    for (int j = 0; j < qMin(5, lines.size()); ++j) {
        lyrSample += lines[j] + " ";
    }
    lyrSample = lyrSample.trimmed();

    QString path = sibFilePath;
    if (!basePath.isEmpty() && path.startsWith(basePath))
        path = path.mid(basePath.length());

    QSqlQuery query(db);
    query.prepare("INSERT INTO songs VALUES (?, ?, ?, ?, ?, ?, ?, ?);");
    query.bindValue(0, id);
    query.bindValue(1, name);
    query.bindValue(2, artist);
    query.bindValue(3, key);
    query.bindValue(4, bpm);
    query.bindValue(5, type);
    query.bindValue(6, lyrSample);
    query.bindValue(7, path);

    bool ok = query.exec();
    query.finish();
    query.clear();
    return ok;
}

int SongDatabase::importSibDatabase(const QString &datPath, const QString &sibBasePath)
{
    QFile file(datPath);
    if (!file.open(QIODevice::ReadOnly))
        return 0;

    const QByteArray data = file.readAll();
    file.close();
    if (data.size() < 494)
        return 0;

    const int count = (int)(*(const quint32*)data.constData());
    if (count <= 0)
        return 0;

    QTextCodec *cp874 = QTextCodec::codecForName("TIS-620");
    if (!cp874) cp874 = QTextCodec::codecForName("Windows-874");

    QSet<QString> existingKeys = songNameArtistKeys();
    int added = 0;
    beginBatch();
    QSqlQuery query(db);
    query.prepare("INSERT INTO songs VALUES (?, ?, ?, ?, ?, ?, ?, ?);");

    const int recSize = 490;
    for (int i = 0; i < count; ++i) {
        const int off = 4 + i * recSize;
        if (off + recSize > data.size())
            break;

        const char *rec = data.constData() + off;
        const QString id = QString::fromLatin1(rec, qstrnlen(rec, 20)).trimmed();
        if (id.isEmpty())
            continue;

        const QString title = cp874 ? cp874->toUnicode(rec + 20, qstrnlen(rec + 20, 100)).trimmed()
                                    : QString::fromLatin1(rec + 20, qstrnlen(rec + 20, 100)).trimmed();
        const QString artist = cp874 ? cp874->toUnicode(rec + 120, qstrnlen(rec + 120, 100)).trimmed()
                                     : QString::fromLatin1(rec + 120, qstrnlen(rec + 120, 100)).trimmed();
        const QString key = QString::fromLatin1(rec + 480, qstrnlen(rec + 480, 6)).trimmed();
        const QString songType = QString::fromLatin1(rec + 220, qstrnlen(rec + 220, 30)).trimmed();

        const QString songKey = makeSongKey(title, artist);
        if (!songKey.isEmpty() && existingKeys.contains(songKey))
            continue;

        QString relPath;
        const QChar firstChar = id.isEmpty() ? QChar('0') : id.at(0).toUpper();
        if (songType == "SIBKLDEMO") {
            relPath = QStringLiteral("/SIBKLDEMO/") + QString(firstChar) + QStringLiteral("/") + id + QStringLiteral(".sibkldemo");
        } else {
            relPath = QStringLiteral("/") + QString(firstChar) + QStringLiteral("/") + id + QStringLiteral(".sib");
        }

        query.bindValue(0, id);
        query.bindValue(1, title);
        query.bindValue(2, artist);
        query.bindValue(3, key);
        query.bindValue(4, 120);
        query.bindValue(5, QStringLiteral("SIB"));
        query.bindValue(6, QString());
        query.bindValue(7, relPath);

        if (query.exec()) {
            added++;
            if (!songKey.isEmpty())
                existingKeys.insert(songKey);
        }
    }

    endBatch();
    return added;
}

bool SongDatabase::insertKAR(const QString &karPath, const QString &songId, const QString &karFilePath, const QString &fileName)
{
    QString id = songId;

    MidiFile mid;
    if (!mid.read(karFilePath))
        return false;

    int bpm = 120;
    if (mid.tempoEvents().size() > 0)
        bpm = mid.tempoEvents()[0]->bpm();

    QString name = fileName.section(".", 0, 0);
    QString type = "KAR";

    QString path = karFilePath;
    path = path.replace(karPath, "");

    QString lyr = "";
    QStringList lyrics = mid.lyrics().split(QRegExp("\n|\r\n|\r"));
    if (lyrics.size() > 0)
        lyr += lyrics[0] + " ";
    if (lyrics.size() > 1)
        lyr += lyrics[1] + " ";
    if (lyrics.size() > 2)
        lyr += lyrics[2] + " ";
    if (lyrics.size() > 3)
        lyr += lyrics[3];

    QSqlQuery query(db);
    query.prepare("INSERT INTO songs VALUES "
                  "(?, ?, ?, ?, ?, ?, ?, ?);");
    query.bindValue(0, id);
    query.bindValue(1, name);
    query.bindValue(2, "");
    query.bindValue(3, "");
    query.bindValue(4, bpm);
    query.bindValue(5, type);
    query.bindValue(6, lyr);
    query.bindValue(7, path);

    query.exec();
    query.finish();
    query.clear();

    return true;
}

QString SongDatabase::emkFolder() const
{
    return _hnkPath.isEmpty() ? QFileInfo(_ncnPath).dir().absoluteFilePath("EMK") : _hnkPath;
}

bool SongDatabase::hasAnySong()
{
    QSqlQuery q(db);
    return q.exec("SELECT 1 FROM songs LIMIT 1") && q.next();
}

bool SongDatabase::hasSongType(const QString &type)
{
    QSqlQuery q(db);
    q.prepare("SELECT 1 FROM songs WHERE songtype = ? LIMIT 1");
    q.bindValue(0, type);
    return q.exec() && q.next();
}

QMap<QString, int> SongDatabase::countByType()
{
    QMap<QString, int> m;
    QSqlQuery q(db);
    if (q.exec("SELECT songtype, count(*) FROM songs GROUP BY songtype"))
        while (q.next())
            m.insert(q.value(0).toString(), q.value(1).toInt());
    return m;
}

QStringList SongDatabase::videoFilters()
{
    return SongFormats::globs(SongFormats::videoExts());     // the same list as adding songs
}

bool SongDatabase::insertVideo(const QString &videoPath, const QString &videoFilePath, const QString &fileName,
                               const QString &type, const QString &idPrefix)
{
    // File name patterns: "12345 Name - Artist.mp4", "Name - Artist.mp4" or just "Name.mp4".
    // Ids get a prefix ("V" video, "M" MP3) so they never collide with NCN song numbers.
    QString base = fileName.left(fileName.lastIndexOf('.'));
    QString id = idPrefix + "-------";

    QRegExp numPrefix("^(\\d+)[\\s_\\-.]+(.*)$");
    if (numPrefix.indexIn(base) == 0 && !numPrefix.cap(2).trimmed().isEmpty()) {
        id = idPrefix + numPrefix.cap(1);
        base = numPrefix.cap(2);
    } else {
        // no number in the file name (e.g. YouTube downloads): take the first free number from 50001
        QSet<qint64> used;
        QSqlQuery q(db);
        q.prepare("SELECT id FROM songs WHERE id LIKE ?;");
        q.bindValue(0, idPrefix + "%");
        if (q.exec())
            while (q.next())
                used.insert(q.value(0).toString().mid(idPrefix.length()).toLongLong());
        q.finish();
        qint64 n = 50001;
        while (used.contains(n))
            n++;
        id = idPrefix + QString::number(n);
    }

    QString name = base.trimmed();
    QString artist = "";
    int sep = base.indexOf(" - ");
    if (sep > 0) {
        name = base.left(sep).trimmed();
        artist = base.mid(sep + 3).trimmed();
    }

    QString path = videoFilePath;
    path = path.replace(videoPath, "");

    QSqlQuery query(db);
    query.prepare("INSERT INTO songs VALUES "
                  "(?, ?, ?, ?, ?, ?, ?, ?);");
    query.bindValue(0, id);
    query.bindValue(1, name);
    query.bindValue(2, artist);
    query.bindValue(3, "");
    query.bindValue(4, 0);
    query.bindValue(5, type);
    query.bindValue(6, "");
    query.bindValue(7, path);

    bool ok = query.exec();
    query.finish();
    query.clear();

    return ok;
}

Song* SongDatabase::nextType(const QString &s)
{
    Song *sg = song;
    switch (searchType) {
    case SearchType::ByAll:
        searchType = SearchType::ById;
        sg = search(s);
        break;
    case SearchType::ById:
        searchType = SearchType::ByName;
        sg = search(_searchText);
        break;
    case SearchType::ByName:
        searchType = SearchType::ByArtist;
        sg = search(_searchText);
        break;
    case SearchType::ByArtist:
        searchType = SearchType::ByVideo;
        sg = search(_searchText);
        break;
    case SearchType::ByVideo:
        searchType = SearchType::ByLyrics;
        sg = search(_searchText);
        break;
    case SearchType::ByLyrics:
        searchType = SearchType::ByTempo;
        sg = search(_searchText);
        break;
    case SearchType::ByTempo:
        searchType = SearchType::ByAll;
        sg = search(_searchText);
        break;
    }
    return sg;
}

bool SongDatabase::showRows(const QVector<qint64> &rows, const QString &text, int pos, int lyricsFrom)
{
    fuzzyMode = false;
    listMode = false;
    fuzzyRows.clear();
    fuzzyPos = 0;
    lyricsStart = -1;
    lastFound = false;
    _searchText = text;
    if (rows.isEmpty())
        return false;
    pos = qBound(0, pos, rows.size() - 1);
    // the song at pos, else the next one there is (songs can be deleted since)
    for (int i = pos; i < rows.size() + pos; ++i) {
        const int k = i % rows.size();
        if (loadRow(rows[k])) {
            fuzzyRows = rows;
            fuzzyPos = k;
            fuzzyMode = true;
            listMode = true;
            lyricsStart = lyricsFrom;
            lastFound = true;
            break;
        }
    }
    return lastFound;
}


static QString byAllSql();
static void bindByAll(QSqlQuery &q, const QString &s);

QVector<qint64> SongDatabase::rowsForKeys(const QString &dbFile, const QVector<QPair<QString, QString>> &keys,
                                         const QString &exactText, QVector<qint64> &names)
{
    QVector<qint64> out;
    if (keys.isEmpty()) return out;
    const QString conn = "rowsforkeys-" + QUuid::createUuid().toString();
    {
        QSqlDatabase d = QSqlDatabase::addDatabase("QSQLITE", conn);
        d.setDatabaseName(dbFile);
        d.setConnectOptions("QSQLITE_OPEN_READONLY;QSQLITE_ENABLE_SHARED_CACHE;QSQLITE_BUSY_TIMEOUT=3000");
        if (d.open()) {
            // These transient IDs are reloaded on selection. Do not hold a table read
            // lock across a song import or a queue update in the main connection.
            d.exec("PRAGMA read_uncommitted=1");
            out = rowsForOn(d, keys);
            if (!out.isEmpty() && !exactText.isEmpty()) {
                // Avoid fetching lyrics and paths for the 300 rows used only for deduplication.
                QSqlQuery q(d);
                q.setForwardOnly(true);
                q.prepare(byAllSql().replace("SELECT * FROM songs", "SELECT rowid AS rid FROM songs") + " LIMIT 300");
                bindByAll(q, exactText);
                if (q.exec())
                    while (names.size() < 300 && q.next())
                        names.append(q.value(0).toLongLong());
            }
            d.close();
        }
    }
    QSqlDatabase::removeDatabase(conn);
    return out;
}

QVector<qint64> SongDatabase::rowsFor(const QVector<QPair<QString, QString>> &keys)
{
    return rowsForOn(db, keys);
}

// NCN first, then EMK, then SIB, by name
QVector<qint64> SongDatabase::rowsForOn(QSqlDatabase &db, const QVector<QPair<QString, QString>> &keys)
{
    struct R { qint64 row; int type; QString name; };
    QVector<R> found;
    QSqlQuery q(db);
    q.prepare("SELECT rowid, name FROM songs WHERE songtype = ? AND path = ?");
    for (const auto &k : keys) {
        q.bindValue(0, k.first);
        q.bindValue(1, k.second);
        if (q.exec() && q.next())
            found.append({ q.value(0).toLongLong(), k.first == "NCN" ? 0 : (k.first == "EMK" ? 1 : 2), q.value(1).toString() });
        q.finish();
    }
    std::stable_sort(found.begin(), found.end(), [](const R &a, const R &b) {
        return a.name != b.name ? a.name < b.name : a.type < b.type;
    });
    QVector<qint64> out;
    for (const R &r : found)
        out.append(r.row);
    return out;
}

QVector<qint64> SongDatabase::rowsByTempo(int bpm, int within)
{
    QVector<qint64> out;
    QSqlQuery q(db);
    q.prepare("SELECT rowid FROM songs WHERE tempo BETWEEN ? AND ? AND songtype NOT IN ('VIDEO', 'MP3') "
              "ORDER BY abs(tempo - ?), name, artist LIMIT 3000");
    q.bindValue(0, bpm - within);
    q.bindValue(1, bpm + within);
    q.bindValue(2, bpm);
    if (q.exec())
        while (q.next())
            out.append(q.value(0).toLongLong());
    return out;
}

void setSong(Song *s, QSqlQuery *qry) {
    s->setId(qry->value(0).toString());
    s->setName(qry->value(1).toString());
    s->setArtist(qry->value(2).toString());
    s->setKey(qry->value(3).toString());
    s->setTempo(qry->value(4).toInt());
    s->setSongType(qry->value(5).toString());
    s->setLyrics(qry->value(6).toString());
    s->setPath(qry->value(7).toString());

    s->setBpmSpeed(0);
    s->setTranspose(0);
}

// "Search all": video / MP3 songs (the user's own files, few) whose name or artist
// contains the text come first - downloaded clip names usually start with words like
// "คาราโอเกะ", so a prefix match would never find them. Then id, name and artist prefix
// matches, then names containing the text in the middle, then KAR files by name.
static QString byAllSql()
{
    return "SELECT * FROM (SELECT * FROM songs WHERE songtype IN ('VIDEO','MP3') AND (name LIKE ? OR artist LIKE ?) ORDER BY name, artist, id) "
           "UNION ALL "
           "SELECT * FROM (SELECT * FROM songs WHERE id LIKE ? AND songtype NOT IN ('KAR','VIDEO','MP3') ORDER BY id, name, artist) "
           "UNION ALL "
           "SELECT * FROM (SELECT * FROM songs WHERE name LIKE ? AND songtype NOT IN ('KAR','VIDEO','MP3') ORDER BY name, artist, id) "
           "UNION ALL "
           "SELECT * FROM (SELECT * FROM songs WHERE artist LIKE ? AND songtype NOT IN ('KAR','VIDEO','MP3') ORDER BY artist, name, id) "
           "UNION ALL "
           "SELECT * FROM (SELECT * FROM songs WHERE name LIKE ? AND name NOT LIKE ? AND songtype NOT IN ('KAR','VIDEO','MP3') ORDER BY name, artist, id) "
           "UNION ALL "
           "SELECT * FROM (SELECT * FROM songs WHERE name LIKE ? AND songtype = 'KAR' ORDER BY name, artist, id) ";
}

static void bindByAll(QSqlQuery &q, const QString &s)
{
    q.bindValue(0, "%" + s + "%");
    q.bindValue(1, "%" + s + "%");
    q.bindValue(2, s + "%");
    q.bindValue(3, s + "%");
    q.bindValue(4, s + "%");
    q.bindValue(5, "%" + s + "%");
    q.bindValue(6, s + "%");
    q.bindValue(7, "%" + s + "%");
}

static const char *kByVideoSql =
    "SELECT * FROM songs WHERE songtype IN ('VIDEO','MP3') AND (name LIKE ? OR artist LIKE ?) "
    "ORDER BY name, artist, id";

static void bindSearch(QSqlQuery &q, SearchType t, const QString &s)
{
    if (t == SearchType::ByAll) {
        bindByAll(q, s);
    } else if (t == SearchType::ByVideo) {
        q.bindValue(0, "%" + s + "%");
        q.bindValue(1, "%" + s + "%");
    } else {
        q.bindValue(0, s + "%");
    }
}

void SongDatabase::startFuzzyIndex()
{
    if (!fuzzy)
        fuzzy = new SongFuzzy();
    fuzzy->build(db.databaseName());
}

// The song table and its indexes into SQLite's own page cache: the program's memory, which the
// working-set minimum keeps in RAM (MainWindow "keep in RAM"). Windows' file cache lost them
// while the soundfonts loaded, and a search with no exact match read the table from a USB hard
// disk on the screen's thread: 26 s (2026-12-12). Takes ~1 s at start-up (file in Windows' cache).
void SongDatabase::fillCache()
{
    const qint64 kb = QFileInfo(db.databaseName()).size() / 1024;
    const qint64 want = qBound<qint64>(8192, kb + kb / 4, 512 * 1024);
    QSqlQuery q(db);
    q.exec(QString("PRAGMA cache_size = -%1").arg(want));
    // Warm both the preference table and its lookup index before the first song.
    typicalLoudness({"NCN", "EMK", "SIB", "HNK", "KAR"});
    if (q.exec("SELECT count(*) FROM song_prefs WHERE songtype >= ''")) q.next();
    // (path comes after the long lyrics column: left out, its overflow pages are not needed)
    for (const char *sql : { "SELECT count(*) FROM songs WHERE (id || name || artist || songtype) LIKE '%\x01%'",
                             "SELECT count(*) FROM songs INDEXED BY id_idx WHERE id > ''",
                             "SELECT count(*) FROM songs INDEXED BY name_idx WHERE name > ''",
                             "SELECT count(*) FROM songs INDEXED BY artist_idx WHERE artist > ''",
                             "SELECT count(*) FROM songs INDEXED BY compound_idx WHERE id > ''",
                             "SELECT count(*) FROM songs INDEXED BY type_path_idx WHERE songtype > ''" }) {
        if (q.exec(QString::fromLatin1(sql)))
            q.next();
    }
    q.finish();
}
bool SongDatabase::loadRow(qint64 rowid)
{
    QSqlQuery q(db);
    q.prepare("SELECT * FROM songs WHERE rowid = ?");
    q.bindValue(0, rowid);
    const bool ok = q.exec() && q.next();
    if (ok)
        setSong(song, &q);
    q.finish();
    return ok;
}

Song *SongDatabase::searchFuzzy(const QString &s)
{
    fuzzyMode = false;
    listMode = false;
    fuzzyRows.clear();
    fuzzyPos = 0;
    if (!fuzzy || !fuzzy->isReady())
        return song;
    const QVector<qint64> rows = fuzzy->find(s);
    for (int i = 0; i < rows.size(); ++i) {
        if (loadRow(rows[i])) {             // skips rows deleted since the index was built
            fuzzyRows = rows.mid(i);
            fuzzyMode = true;
            lastFound = true;
            _searchText = s;
            break;
        }
    }
    return song;
}

Song *SongDatabase::search(const QString &s)
{
    QString sql = "";
    fuzzyMode = false;
    listMode = false;
    _searchText = s;
    currentResultIndex = 0;
    lastFound = false;

    if (searchType == SearchType::ByLyrics)
        return song;                    // searched in the background (MainWindow, LyricsIndex)
    if (searchType == SearchType::ByTempo) {
        bool ok = false;
        const int bpm = QString(s).remove(QRegExp("[^0-9]")).toInt(&ok);
        if (ok && bpm >= 30 && bpm <= 300)
            showRows(rowsByTempo(bpm), s);
        return song;
    }

    if (songByCode(s, song)) {          // a code by artist (see assignArtistCodes)
        lastFound = true;
        return song;
    }

    switch (searchType) {
    case SearchType::ByAll:
        sql = byAllSql() + "LIMIT 1";
        break;
    case SearchType::ById:
        sql = "SELECT * FROM songs WHERE id LIKE ? "
              "ORDER BY id, name, artist LIMIT 1";
        break;
    case SearchType::ByName:
        sql = "SELECT * FROM songs WHERE name LIKE ? "
              "ORDER BY name, artist, id LIMIT 1";
        break;
    case SearchType::ByArtist:
        sql = "SELECT * FROM songs WHERE artist LIKE ? "
              "ORDER BY artist, name, id LIMIT 1";
        break;
    case SearchType::ByVideo:
        sql = QString(kByVideoSql) + " LIMIT 1";
        break;
    }

    QSqlQuery query(db);
    query.prepare(sql);
    bindSearch(query, searchType, s);

    if (query.exec()) {
        if (query.next()) {
            setSong(song, &query);
            lastFound = true;
        }
    }
    query.finish();
    query.clear();

    return song;
}

QVector<SongDatabase::ResultRow> SongDatabase::resultWindow(int from, int count)
{
    QVector<ResultRow> out;
    from = qMax(0, from);
    auto take = [&out](QSqlQuery &q) {
        // columns as in setSong(): id, name, artist, keyname, tempo, songtype, ...
        ResultRow r;
        r.id = q.value(0).toString();
        r.name = q.value(1).toString();
        r.artist = q.value(2).toString();
        r.tempo = q.value(4).toInt();
        r.type = q.value(5).toString();
        out.append(r);
    };
    if (fuzzyMode) {                        // a list of rows (fuzzy, lyrics, tempo)
        QSqlQuery q(db);
        q.prepare("SELECT * FROM songs WHERE rowid = ?");
        for (int i = from; i < fuzzyRows.size() && out.size() < count; ++i) {
            q.bindValue(0, fuzzyRows[i]);
            if (q.exec() && q.next())
                take(q);
            q.finish();
        }
        return out;
    }
    if (!lastFound)
        return out;
    QString sql;
    switch (searchType) {                   // as searchNext(), a window of it
    case SearchType::ByAll:    sql = byAllSql(); break;
    case SearchType::ById:     sql = "SELECT * FROM songs WHERE id LIKE ? ORDER BY id, name, artist"; break;
    case SearchType::ByName:   sql = "SELECT * FROM songs WHERE name LIKE ? ORDER BY name, artist, id"; break;
    case SearchType::ByArtist: sql = "SELECT * FROM songs WHERE artist LIKE ? ORDER BY artist, name, id"; break;
    case SearchType::ByVideo:  sql = kByVideoSql; break;
    default: return out;
    }
    // No OFFSET: Qt 5.15's SQLite gets "LIMIT 6 OFFSET 0" wrong on these UNION ALL queries (22 rows
    // came back). LIMIT alone is right; the first `from` rows are skipped here, and the count is
    // kept here too.
    QSqlQuery q(db);
    sql.replace("SELECT * FROM songs", "SELECT id,name,artist,keyname,tempo,songtype FROM songs");
    q.prepare(sql + QString(" LIMIT %1").arg(from + count));
    bindSearch(q, searchType, _searchText);
    if (q.exec()) {
        int i = 0;
        while (q.next() && out.size() < count)
            if (i++ >= from)
                take(q);
    }
    return out;
}

Song *SongDatabase::searchNext()
{
    if (fuzzyMode) {
        while (fuzzyPos + 1 < fuzzyRows.size()) {
            ++fuzzyPos;
            if (loadRow(fuzzyRows[fuzzyPos]))
                break;
        }
        return song;
    }
    QString sql = "";

    switch (searchType) {
    case SearchType::ByAll:
        sql = byAllSql();
        break;
    case SearchType::ById:
        sql = "SELECT * FROM songs WHERE id LIKE ? "
              "ORDER BY id, name, artist";
        break;
    case SearchType::ByName:
        sql = "SELECT * FROM songs WHERE name LIKE ? "
              "ORDER BY name, artist, id";
        break;
    case SearchType::ByArtist:
        sql = "SELECT * FROM songs WHERE artist LIKE ? "
              "ORDER BY artist, name, id";
        break;
    case SearchType::ByVideo:
        sql = kByVideoSql;
        break;
    }

    QSqlQuery q(db);
    q.prepare(sql);

    bindSearch(q, searchType, _searchText);

    if (q.exec() && q.seek(currentResultIndex + 1)) {
        currentResultIndex++;
        setSong(song, &q);
    }

    q.finish();
    q.clear();

    return song;
}

Song *SongDatabase::searchPrevious()
{
    if (fuzzyMode) {
        while (fuzzyPos > 0) {
            --fuzzyPos;
            if (loadRow(fuzzyRows[fuzzyPos]))
                break;
        }
        return song;
    }
    QString sql = "";

    switch (searchType) {
    case SearchType::ByAll:
        sql = byAllSql();
        break;
    case SearchType::ById:
        sql = "SELECT * FROM songs WHERE id LIKE ? "
              "ORDER BY id, name, artist";
        break;
    case SearchType::ByName:
        sql = "SELECT * FROM songs WHERE name LIKE ? "
              "ORDER BY name, artist, id";
        break;
    case SearchType::ByArtist:
        sql = "SELECT * FROM songs WHERE artist LIKE ? "
              "ORDER BY artist, name, id";
        break;
    case SearchType::ByVideo:
        sql = kByVideoSql;
        break;
    }

    QSqlQuery q(db);
    q.prepare(sql);

    bindSearch(q, searchType, _searchText);

    if (q.exec() && q.seek(currentResultIndex - 1)) {
        currentResultIndex--;
        setSong(song, &q);
    }

    q.finish();
    q.clear();

    return song;
}

bool SongDatabase::removeSong(Song &s)
{
    QSqlQuery q(db);
    q.prepare("DELETE FROM songs WHERE id = ? AND songtype = ? AND path = ?");
    q.bindValue(0, s.id());
    q.bindValue(1, s.songType());
    q.bindValue(2, s.path());
    const bool ok = q.exec() && q.numRowsAffected() > 0;
    q.finish();
    return ok;
}

bool SongDatabase::removeCurrentSong(bool removeFromStorage)
{
   QString sql = "DELETE FROM songs WHERE id = ? AND name = ? AND songtype = ? AND path = ?";

   QSqlQuery q(db);
   q.prepare(sql);
   q.bindValue(0, song->id());
   q.bindValue(1, song->name());
   q.bindValue(2, song->songType());
   q.bindValue(3, song->path());

   if (!q.exec())
       return false;

   q.finish();
   q.clear();

   currentResultIndex--;

   if (removeFromStorage)
   {
       if (song->songType() == "NCN")
       {
           QString midFilePath = _ncnPath + song->path();
           QString curFilePath = getCurFilePath(midFilePath);
           QString lyrFilePath = getLyrFilePath(midFilePath);

           QFile f(midFilePath);
           f.remove();

           f.setFileName(curFilePath);
           f.remove();

           f.setFileName(lyrFilePath);
           f.remove();
       }
       else if (song->songType() == "HNK")
       {
           QString path = _hnkPath + song->path();
           QFile f(path);
           f.remove();
       }
       else if (song->songType() == "KAR")
       {
           QString path = _karPath + song->path();
           QFile f(path);
           f.remove();
       }
   }

   return true;
}

void SongDatabase::run()
{
    if (!db.isOpen()) {
        return;
    }
    if (upType == UpdateType::UpdateNewSongs) {
        runNewSongs();
        return;
    }

    // UpdateMedia: only KAR, video and MP3 are scanned again (seconds instead of the
    // half hour a full NCN library takes); the NCN / HNK songs stay as they are
    const bool mediaOnly = (upType == UpdateType::UpdateMedia);

    if (!mediaOnly && !isNCNPath(_ncnPath)) {
        return;
    }

    int count = 0;

    // Count mid file in NCN
    QDir dir(_ncnPath + "/Song");
    QDir hnkDir(_hnkPath);
    QDir karDir(_karPath);

    if (!mediaOnly) {
        QDirIterator iter1(dir.path() ,QStringList() << "*.mid" << "*.MID",
                        QDir::Files, QDirIterator::Subdirectories);
        while (iter1.hasNext()) {
            iter1.next();
            count++;
        }

        QDirIterator iter2(hnkDir.path() ,QStringList() << "*.hnk" << "*.HNK",
                        QDir::Files, QDirIterator::Subdirectories);
        while (iter2.hasNext()) {
            iter2.next();
            count++;
        }
        QDirIterator iterEmk(emkFolder(), QStringList() << "*.emk" << "*.EMK",
                             QDir::Files, QDirIterator::Subdirectories);
        while (iterEmk.hasNext()) {
            iterEmk.next();
            count++;
        }
        if (!_sibPath.isEmpty() && QDir(_sibPath).exists()) {
            QDirIterator iterSib(_sibPath, QStringList() << "*.sib" << "*.SIB", QDir::Files, QDirIterator::Subdirectories);
            while (iterSib.hasNext()) {
                iterSib.next();
                count++;
            }
        }
    }

    QDirIterator iter3(karDir.path() ,QStringList() << "*.kar" << "*.KAR" << "*.mid" << "*.MID",
                    QDir::Files, QDirIterator::Subdirectories);
    while (iter3.hasNext()) {
        iter3.next();
        count++;
    }

    QDir videoDir(_videoPath);
    if (!_videoPath.isEmpty()) {
        QDirIterator iter4(videoDir.path(), videoFilters(), QDir::Files, QDirIterator::Subdirectories);
        while (iter4.hasNext()) {
            iter4.next();
            count++;
        }
    }

    const QStringList mp3Filters = SongFormats::globs(SongFormats::audioExts());   // MP3, WAV, FLAC, M4A ...
    QDir mp3Dir(_mp3Path);
    if (!_mp3Path.isEmpty()) {
        QDirIterator iter5(mp3Dir.path(), mp3Filters, QDir::Files, QDirIterator::Subdirectories);
        while (iter5.hasNext()) {
            iter5.next();
            count++;
        }
    }

    upCount = count;
    emit updateCountChanged(count);

    upTing = true;

    // Only the types whose folder is on this computer now are deleted and read again. The old code
    // deleted every song (also EMK and SIB, which it never read again: ~220,000 songs gone), and a
    // folder on an unplugged drive emptied that type.
    auto here = [](const QString &p) { return !p.isEmpty() && QDir(p).exists(); };
    QStringList rescan;
    if (!mediaOnly) {
        rescan << "NCN";
        if (here(_hnkPath)) rescan << "HNK";
        if (here(emkFolder())) rescan << "EMK";
        if (here(_sibPath)) rescan << "SIB";
    }
    if (here(_karPath)) rescan << "KAR";
    if (here(_videoPath)) rescan << "VIDEO";
    if (here(_mp3Path)) rescan << "MP3";
    QSqlQuery q(db);
    q.exec("DELETE FROM songs WHERE songtype IN ('" + rescan.join("','") + "')");
    if (!mediaOnly)
        q.exec("vacuum");
    q.finish();
    q.clear();

    beginBatch();

    if (!mediaOnly)
        dropIndex();


    // Update NCN
    int i = 0;
    int erCount = 0;
    QDirIterator it(dir.path() ,QStringList() << "*.mid" << "*.MID",
                     QDir::Files, QDirIterator::Subdirectories);
    while (!mediaOnly && it.hasNext()) {

        it.next();

        i++;
        emit updatePositionChanged(i);
        emit updateSongNameChanged(it.fileName());

        QString id = it.fileName().section(".", 0, 0);

        bool result = insertNCN(_ncnPath, id, it.filePath());

        if (!result)
            erCount ++;
    }


    // Update HNK
    QDirIterator it2(hnkDir.path() ,QStringList() << "*.hnk" << "*.HNK",
                     QDir::Files, QDirIterator::Subdirectories);
    while (!mediaOnly && it2.hasNext()) {

        it2.next();

        i++;
        emit updatePositionChanged(i);
        emit updateSongNameChanged(it2.fileName());

        QString hnkId = it2.fileName().section(".", 0, 0);

        bool result = insertHNK(_hnkPath, hnkId, it2.filePath());

        if (!result)
            erCount ++;
    }

    // Update EMK
    if (!mediaOnly && rescan.contains("EMK")) {
        const QString emkDir = emkFolder();
        QDirIterator itE(emkDir, QStringList() << "*.emk" << "*.EMK", QDir::Files, QDirIterator::Subdirectories);
        while (itE.hasNext()) {
            itE.next();
            i++;
            emit updatePositionChanged(i);
            emit updateSongNameChanged(itE.fileName());
            if (!insertEMK(emkDir, itE.fileName().section(".", 0, 0), itE.filePath()))
                erCount++;
        }
    }

    // Update SIB
    if (!mediaOnly && rescan.contains("SIB")) {
        QDirIterator itS(_sibPath, QStringList() << "*.sib" << "*.SIB", QDir::Files, QDirIterator::Subdirectories);
        while (itS.hasNext()) {
            itS.next();
            i++;
            emit updatePositionChanged(i);
            emit updateSongNameChanged(itS.fileName());
            if (!insertSIB(_sibPath, itS.fileName().section(".", 0, 0), itS.filePath()))
                erCount++;
        }
    }

    // Update KAR
    QDirIterator it3(karDir.path() ,QStringList() << "*.kar" << "*.KAR" << "*.mid" << "*.MID",
                     QDir::Files, QDirIterator::Subdirectories);
    while (it3.hasNext()) {

        it3.next();

        i++;
        emit updatePositionChanged(i);
        emit updateSongNameChanged(it3.fileName());

        QString karId = "-------";

        bool result = insertKAR(_karPath, karId, it3.filePath(), it3.fileName());

        if (!result)
            erCount ++;
    }

    // Update video
    if (!_videoPath.isEmpty()) {
        QDirIterator it4(videoDir.path(), videoFilters(), QDir::Files, QDirIterator::Subdirectories);
        while (it4.hasNext()) {

            it4.next();

            i++;
            emit updatePositionChanged(i);
            emit updateSongNameChanged(it4.fileName());

            if (!insertVideo(_videoPath, it4.filePath(), it4.fileName()))
                erCount ++;
        }
    }

    // Update MP3 (+ .lrc lyrics)
    if (!_mp3Path.isEmpty()) {
        QDirIterator it5(mp3Dir.path(), mp3Filters, QDir::Files, QDirIterator::Subdirectories);
        while (it5.hasNext()) {

            it5.next();

            i++;
            emit updatePositionChanged(i);
            emit updateSongNameChanged(it5.fileName());

            if (!insertVideo(_mp3Path, it5.filePath(), it5.fileName(), "MP3", "M"))
                erCount ++;
        }
    }


    endBatch();

    createIndex();

    upTing = false;
}

// Only what changed in the NCN / HNK folders: new files are read and added, rows of deleted files
// are removed. The ~90,000 songs already in the database are not read again, so adding a few
// new songs takes seconds instead of the half hour of a full update.
void SongDatabase::runNewSongs()
{
    newAdded = 0;
    newRemoved = 0;
    if (!isNCNPath(_ncnPath))
        return;

    // what the database has: "TYPE|path" (paths as insertNCN / insertHNK store them)
    QSet<QString> known;
    {
        QSqlQuery q(db);
        q.exec("SELECT songtype, path FROM songs WHERE songtype IN ('NCN', 'HNK', 'EMK', 'SIB')");
        while (q.next())
            known.insert(q.value(0).toString() + "|" + q.value(1).toString().toLower());
        q.finish();
    }

    struct NewFile { QString type, id, file; };
    QVector<NewFile> todo;
    QSet<QString> seen;

    QDir dir(_ncnPath + "/Song");
    QDirIterator it(dir.path(), QStringList() << "*.mid" << "*.MID", QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        QString rel = it.filePath();
        rel = rel.replace(_ncnPath, "");
        const QString key = "NCN|" + rel.toLower();
        seen.insert(key);
        if (!known.contains(key))
            todo.append({ "NCN", it.fileName().section(".", 0, 0), it.filePath() });
    }
    if (!_hnkPath.isEmpty() && QDir(_hnkPath).exists()) {
        QDir hnkDir(_hnkPath);
        QDirIterator it2(hnkDir.path(), QStringList() << "*.hnk" << "*.HNK", QDir::Files, QDirIterator::Subdirectories);
        while (it2.hasNext()) {
            it2.next();
            QString rel = it2.filePath();
            rel = rel.replace(_hnkPath, "");
            const QString key = "HNK|" + rel.toLower();
            seen.insert(key);
            if (!known.contains(key))
                todo.append({ "HNK", it2.fileName().section(".", 0, 0), it2.filePath() });
        }
        const QString emkDir = emkFolder();
        QDirIterator itEmk(emkDir, QStringList() << "*.emk" << "*.EMK", QDir::Files, QDirIterator::Subdirectories);
        while (itEmk.hasNext()) {
            itEmk.next();
            QString rel = itEmk.filePath();
            rel = rel.replace(emkDir, "");      // as insertEMK stores it (it was compared to the NCN folder)
            const QString key = "EMK|" + rel.toLower();
            seen.insert(key);
            if (!known.contains(key))
                todo.append({ "EMK", itEmk.fileName().section(".", 0, 0), itEmk.filePath() });
        }
    } else {
        for (const QString &k : known)      // no HNK folder set: keep its songs as they are
            if (k.startsWith("HNK|") || k.startsWith("EMK|"))
                seen.insert(k);
    }
    if (!_sibPath.isEmpty() && QDir(_sibPath).exists()) {
        QDirIterator itSib(_sibPath, QStringList() << "*.sib" << "*.SIB", QDir::Files, QDirIterator::Subdirectories);
        while (itSib.hasNext()) {
            itSib.next();
            QString rel = itSib.filePath();
            rel = rel.replace(_sibPath, "");
            const QString key = "SIB|" + rel.toLower();
            seen.insert(key);
            if (!known.contains(key))
                todo.append({ "SIB", itSib.fileName().section(".", 0, 0), itSib.filePath() });
        }
    } else {
        for (const QString &k : known)      // no SIB folder here: keep its songs as they are
            if (k.startsWith("SIB|"))
                seen.insert(k);
    }

    upCount = todo.size();
    emit updateCountChanged(upCount);
    upTing = true;
    beginBatch();

    for (const QString &k : known) {
        if (seen.contains(k))
            continue;
        QSqlQuery q(db);
        q.prepare("DELETE FROM songs WHERE songtype = ? AND lower(path) = ?");
        q.bindValue(0, k.section('|', 0, 0));
        q.bindValue(1, k.section('|', 1));
        if (q.exec())
            newRemoved++;



    }



    newSkippedDuplicate = 0;
    QSet<QString> existingKeys = songNameArtistKeys();

    int i = 0;
    for (const NewFile &f : todo) {
        i++;
        emit updatePositionChanged(i);
        emit updateSongNameChanged(QFileInfo(f.file).fileName());

        QString sTitle, sArtist;
        if (f.type == "NCN") {
            QString lyr = getLyrFilePath(f.file);
            QFile lyrF(lyr);
            if (lyrF.open(QFile::ReadOnly)) {
                QStringList lines = Utils::decodeThaiText(lyrF.read(4096)).split(QRegExp("[\r\n]+"), Qt::SkipEmptyParts);
                lyrF.close();
                if (lines.size() > 0) sTitle = lines[0].trimmed();
                if (lines.size() > 1) sArtist = lines[1].trimmed();
            }
        } else if (f.type == "HNK") {
            QByteArray lyrData = HNKFile::lyrData(f.file);
            QTextStream textStream(&lyrData);
            textStream.setCodec("TIS-620");
            sTitle = textStream.readLine().trimmed();
            sArtist = textStream.readLine().trimmed();
        } else if (f.type == "EMK") {
            PTHKCore::EmkSong s = PTHKCore::readEmk(f.file);
            sTitle = s.title.trimmed();
            sArtist = s.artist.trimmed();
        } else if (f.type == "SIB") {
            PTHKCore::SibSong s = PTHKCore::readSib(f.file);
            sTitle = s.title.trimmed();
            sArtist = s.artist.trimmed();
        }
        const QString songKey = makeSongKey(sTitle, sArtist);
        if (!songKey.isEmpty() && existingKeys.contains(songKey)) {
            newSkippedDuplicate++;
            continue;
        }

        const bool ok = (f.type == "NCN") ? insertNCN(_ncnPath, f.id, f.file)
                                          : (f.type == "HNK") ? insertHNK(_hnkPath, f.id, f.file)
                                          : (f.type == "SIB") ? insertSIB(_sibPath, f.id, f.file)
                                          : insertEMK(emkFolder(), f.id, f.file);
        if (ok) {
            if (!songKey.isEmpty())
                existingKeys.insert(songKey);
            newAdded++;
        }
    }

    endBatch();
    upTing = false;
}

QSet<QString> SongDatabase::songPaths(const QString &type)
{
    QSet<QString> out;
    QSqlQuery q(db);
    q.prepare("SELECT path FROM songs WHERE songtype = ?");
    q.bindValue(0, type);
    if (q.exec())
        while (q.next())
            out.insert(q.value(0).toString().toLower());
    return out;
}

void SongDatabase::beginBatch()
{
    ++revision;
    db.transaction();
}
void SongDatabase::endBatch()
{
    if (!db.commit()) db.rollback();
    ++revision;
}

QString SongDatabase::makeSongKey(const QString &name, const QString &artist)
{
    const QString n = name.simplified().toLower();
    const QString a = artist.simplified().toLower();
    if (n.isEmpty())
        return QString();
    return n + "|" + a;
}

QSet<QString> SongDatabase::songNameArtistKeys()
{
    QSet<QString> keys;
    QSqlQuery q(db);
    if (q.exec("SELECT name, artist FROM songs")) {
        while (q.next()) {
            const QString k = makeSongKey(q.value(0).toString(), q.value(1).toString());
            if (!k.isEmpty())
                keys.insert(k);
        }
    }
    return keys;
}

void SongDatabase::createIndex()
{
    QSqlQuery query(db);
    QString sql;

    sql = "CREATE INDEX id_idx ON songs(id); ";
    query.exec(sql);
    query.finish();
    query.clear();

    sql = "CREATE INDEX name_idx ON songs(name); ";
    query.exec(sql);
    query.finish();
    query.clear();

    sql = "CREATE INDEX artist_idx ON songs(artist); ";
    query.exec(sql);
    query.finish();
    query.clear();

    sql = "CREATE INDEX compound_idx ON songs(id,name,artist); ";
    query.exec(sql);
    query.finish();
    query.clear();
}

void SongDatabase::dropIndex()
{
    QSqlQuery q(db);
    QString sql;

    sql = "DROP INDEX id_idx; ";
    q.exec(sql);
    q.finish();
    q.clear();

    sql = "DROP INDEX name_idx; ";
    q.exec(sql);
    q.finish();
    q.clear();

    sql = "DROP INDEX artist_idx; ";
    q.exec(sql);
    q.finish();
    q.clear();

    sql = "DROP INDEX compound_idx; ";
    q.exec(sql);
    q.finish();
    q.clear();
}
