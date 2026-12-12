#include "Config.h"
#include "YouTube.h"
#include "PerfMode.h"

#ifdef Q_OS_WIN
#include <windows.h>
static void setLowPriorityProcess(QProcess *p)
{
    p->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
        args->flags |= BELOW_NORMAL_PRIORITY_CLASS | CREATE_NO_WINDOW;
    });
}
#else
static void setLowPriorityProcess(QProcess *) {}
#endif

#include <QApplication>
#include <functional>
#include <memory>
#include <cstring>
#include <QCryptographicHash>
#include <QCheckBox>
#include <QClipboard>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>

#include <QDateTime>
#include <QInputDialog>
#include <QGridLayout>
#include <QRandomGenerator>
#include <QSet>
#include <algorithm>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QListWidget>
#include <QLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QToolTip>
#include <QHelpEvent>
#include <QAbstractItemView>
#include <QScreen>
#include <QSettings>
#include <QTextLayout>
#include <QProgressDialog>

#ifdef PTHK_WEBENGINE
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineScript>
#include <QWebEngineScriptCollection>
#include <QWebEngineSettings>
#endif

static const char *YTDLP_URL  = "https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp.exe";
static const char *FFMPEG_URL = "https://github.com/yt-dlp/FFmpeg-Builds/releases/download/latest/ffmpeg-master-latest-win64-gpl.zip";

QString YtTools::toolsDir()
{
    // portable (flash drive / external HD): next to the program, so they travel with it
    // (the AI models go to the "models" folder beside it)
    if (Config::isPortableMode())
        return QDir::fromNativeSeparators(QApplication::applicationDirPath()) + "/Tools/tools";
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/PTHK Karaoke/tools";
}

static QString findTool(const QString &exe)
{
    for (const QString &dir : { YtTools::toolsDir(), QApplication::applicationDirPath() }) {
        QString p = dir + "/" + exe;
        if (QFile::exists(p))
            return p;
    }
    return QStandardPaths::findExecutable(exe);
}

QString YtTools::ytdlpPath()  { return findTool("yt-dlp.exe"); }
QString YtTools::ffmpegPath() { return findTool("ffmpeg.exe"); }

QStringList YtTools::formatArgs(int maxHeight)
{
    const QString v = QString("bv*[vcodec^=avc1][height<=%1]").arg(maxHeight);
    return {
        "-f", v + "+ba[acodec=opus]/" + v + "+ba[ext=m4a]/b[ext=mp4]/bv*+ba/b",
        // a plain copy into .mkv (a second); the sound is made into AAC by convertForWindows
        "--merge-output-format", "mkv",
    };
}

QString YtTools::convertedName(const QString &in)
{
    const QFileInfo fi(in);
    return fi.absolutePath() + "/" + fi.completeBaseName() + ".mp4";
}

QProcess *YtTools::convertForWindows(QObject *ctx, const QString &in, const std::function<void(int)> &onProgress,
                                     const std::function<void(const QString &)> &onDone)
{
    if (QFileInfo(in).suffix().compare("mp4", Qt::CaseInsensitive) == 0) {
        onDone(in);                                 // already a Windows file (an mp4 with AAC)
        return nullptr;
    }
    const QString out = convertedName(in);
    QProcess *p = new QProcess(ctx);
    p->setProcessChannelMode(QProcess::MergedChannels);
    auto durSec = std::make_shared<double>(0.0);
    QObject::connect(p, &QProcess::readyRead, ctx, [p, durSec, onProgress]() {
        static const QRegularExpression durRx("Duration:\\s*(\\d+):(\\d+):(\\d+(?:\\.\\d+)?)");
        static const QRegularExpression posRx("^out_time_(?:us|ms)=(\\d+)");
        while (p->canReadLine()) {
            const QString line = QString::fromUtf8(p->readLine()).trimmed();
            if (*durSec <= 0) {
                const QRegularExpressionMatch d = durRx.match(line);
                if (d.hasMatch())
                    *durSec = d.captured(1).toDouble() * 3600 + d.captured(2).toDouble() * 60 + d.captured(3).toDouble();
            }
            const QRegularExpressionMatch m = posRx.match(line);
            if (m.hasMatch() && *durSec > 0)
                onProgress(qBound(0, int(m.captured(1).toDouble() / 1e6 / *durSec * 100.0), 100));
        }
    });
    QObject::connect(p, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), ctx,
                     [p, in, out, onDone](int code, QProcess::ExitStatus st) {
        p->deleteLater();
        const bool ok = st == QProcess::NormalExit && code == 0 && QFileInfo(out).size() > 0;
        if (ok) {
            QFile::remove(in);
            onDone(out);
        } else {
            QFile::remove(out);
            QFile::remove(in);
            onDone(QString());
        }
    });
    p->start(ffmpegPath(), {
        "-y", "-hide_banner", "-i", in,
        "-map", "0:v:0?", "-map", "0:a:0?",
        "-c:v", "copy",
        // the fast coder: 5.4 s instead of 12.6 s for a 5 min song, the same level and top end
        // (measured 2026-11-14); the song waits for this before it starts
        "-c:a", "aac", "-aac_coder", "fast", "-b:a", "256k", "-cutoff", "20000",     // full range: no top cut at 16 kHz
        "-progress", "pipe:1", "-nostats",
        out
    });
    return p;
}

bool YtTools::isYouTubeUrl(const QString &text)
{
    QUrl u = QUrl::fromUserInput(text.trimmed());
    QString host = u.host().toLower();
    if (host.endsWith("youtu.be"))
        return u.path().length() > 1;
    if (!host.endsWith("youtube.com"))
        return false;
    QString path = u.path();
    return (path == "/watch" && QUrlQuery(u).hasQueryItem("v"))
            || path.startsWith("/shorts/") || path.startsWith("/live/");
}

// ---------------------------------------------------------------------------

YouTubeDownloadDialog::YouTubeDownloadDialog(const QString &outDir, const QString &url, QWidget *parent)
    : QDialog(parent), outDir(outDir)
{
    setWindowTitle(tr("ดาวน์โหลดเพลงจาก YouTube"));
    setMinimumWidth(560);

    QString initial = url;
    if (initial.isEmpty() && YtTools::isYouTubeUrl(QApplication::clipboard()->text()))
        initial = QApplication::clipboard()->text().trimmed();

    edUrl = new QLineEdit(initial, this);
    edUrl->setPlaceholderText(tr("วางลิงก์ YouTube เช่น https://www.youtube.com/watch?v=..."));
    chkQueue = new QCheckBox(tr("ดาวน์โหลดเสร็จแล้วเพิ่มเข้าคิวเล่น"), this);
    chkQueue->setChecked(true);
    progress = new QProgressBar(this);
    progress->setRange(0, 100);
    progress->setValue(0);
    lbStatus = new QLabel(tr("ไฟล์จะถูกเก็บที่: ") + QDir::toNativeSeparators(outDir), this);
    lbStatus->setWordWrap(true);
    QLabel *note = new QLabel(tr("<small style='color:gray'>ใช้เฉพาะคลิปที่คุณมีสิทธิ์ใช้ "
                                 "(การดาวน์โหลดอาจขัดเงื่อนไขของ YouTube และเพลงมีลิขสิทธิ์ของเจ้าของ)</small>"), this);
    note->setWordWrap(true);

    btnStart = new QPushButton(tr("ดาวน์โหลด"), this);
    btnStart->setDefault(true);
    QPushButton *btnClose = new QPushButton(tr("ปิด"), this);
    connect(btnStart, &QPushButton::clicked, this, &YouTubeDownloadDialog::start);
    connect(btnClose, &QPushButton::clicked, this, &YouTubeDownloadDialog::reject);

    QHBoxLayout *h = new QHBoxLayout();
    h->addWidget(chkQueue);
    h->addStretch(1);
    h->addWidget(btnStart);
    h->addWidget(btnClose);

    QVBoxLayout *v = new QVBoxLayout(this);
    v->addWidget(new QLabel(tr("ลิงก์ YouTube:"), this));
    v->addWidget(edUrl);
    v->addWidget(progress);
    v->addWidget(lbStatus);
    v->addWidget(note);
    v->addLayout(h);
}

YouTubeDownloadDialog::~YouTubeDownloadDialog()
{
    if (proc) {
        proc->disconnect(this);
        proc->kill();
        proc->waitForFinished(3000);
    }
}

void YouTubeDownloadDialog::reject()
{
    if (proc) {
        proc->disconnect(this);
        proc->kill();
        proc->waitForFinished(3000);
    }
    QDialog::reject();
}

void YouTubeDownloadDialog::setBusy(bool busy)
{
    btnStart->setEnabled(!busy);
    edUrl->setEnabled(!busy);
}

void YouTubeDownloadDialog::start()
{
    if (!YtTools::isYouTubeUrl(edUrl->text())) {
        lbStatus->setText(tr("ลิงก์นี้ไม่ใช่ลิงก์คลิป YouTube"));
        return;
    }
    if (YtTools::ytdlpPath().isEmpty() || YtTools::ffmpegPath().isEmpty()) {
        int r = QMessageBox::question(this, windowTitle(),
                    tr("ครั้งแรกต้องดาวน์โหลดตัวช่วย (ครั้งเดียว):\n"
                       "  - yt-dlp (ประมาณ 18 MB) จาก github.com/yt-dlp/yt-dlp\n"
                       "  - ffmpeg (ดาวน์โหลดประมาณ 190 MB) จาก github.com/yt-dlp/FFmpeg-Builds\n\n"
                       "เก็บไว้ที่ %1\nดาวน์โหลดเลยไหม?").arg(QDir::toNativeSeparators(YtTools::toolsDir())));
        if (r != QMessageBox::Yes)
            return;
        fetchTools();
        return;
    }
    runYtdlp();
}

// Tools are fetched with the curl.exe built into Windows (Schannel TLS, so no OpenSSL DLLs needed).
void YouTubeDownloadDialog::fetchTools()
{
    QDir().mkpath(YtTools::toolsDir());
    pendingTools.clear();
    if (YtTools::ytdlpPath().isEmpty())
        pendingTools << YTDLP_URL;
    if (YtTools::ffmpegPath().isEmpty())
        pendingTools << FFMPEG_URL;
    setBusy(true);
    fetchNext();
}

void YouTubeDownloadDialog::fetchNext()
{
    if (pendingTools.isEmpty()) {
        setBusy(false);
        if (YtTools::ytdlpPath().isEmpty() || YtTools::ffmpegPath().isEmpty()) {
            lbStatus->setText(tr("ดาวน์โหลดตัวช่วยไม่สำเร็จ ตรวจสอบอินเทอร์เน็ตแล้วลองใหม่"));
            return;
        }
        runYtdlp();
        return;
    }

    const QString url = pendingTools.takeFirst();
    const bool isZip = url.endsWith(".zip");
    const QString dir = YtTools::toolsDir();
    const QString target = dir + (isZip ? "/ffmpeg.zip" : "/yt-dlp.exe.part");

    lbStatus->setText(isZip ? tr("กำลังดาวน์โหลด ffmpeg...") : tr("กำลังดาวน์โหลด yt-dlp..."));
    progress->setValue(0);

    proc = new QProcess(this);
    proc->setProcessChannelMode(QProcess::MergedChannels);
    connect(proc, &QProcess::readyRead, this, [this]() {
        static const QRegularExpression re("(\\d+(?:\\.\\d+)?)%");
        QString out = QString::fromLatin1(proc->readAll());
        auto it = re.globalMatch(out);
        QString last;
        while (it.hasNext())
            last = it.next().captured(1);
        if (!last.isEmpty())
            progress->setValue(int(last.toDouble()));
    });
    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, isZip, dir, target](int code, QProcess::ExitStatus st) {
        proc->deleteLater();
        if (st != QProcess::NormalExit || code != 0) {
            QFile::remove(target);
            pendingTools.clear();
            fetchNext();
            return;
        }
        if (!isZip) {
            QFile::remove(dir + "/yt-dlp.exe");
            QFile::rename(target, dir + "/yt-dlp.exe");
            fetchNext();
            return;
        }
        // unpack only ffmpeg.exe / ffprobe.exe out of the zip (tar.exe ships with Windows 10+)
        lbStatus->setText(tr("กำลังแตกไฟล์ ffmpeg..."));
        const QString tmp = dir + "/ffmpeg-unpack";
        QDir(tmp).removeRecursively();
        QDir().mkpath(tmp);
        QProcess tar;
        tar.start("tar.exe", { "-xf", QDir::toNativeSeparators(target), "-C", QDir::toNativeSeparators(tmp) });
        tar.waitForFinished(300000);
        QDirIterator it(tmp, { "ffmpeg.exe", "ffprobe.exe" }, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            QString f = it.next();
            QString dst = dir + "/" + QFileInfo(f).fileName();
            QFile::remove(dst);
            QFile::rename(f, dst);
        }
        QDir(tmp).removeRecursively();
        QFile::remove(target);
        fetchNext();
    });
    proc->start("curl.exe", { "-L", "--fail", "-#", "-o", QDir::toNativeSeparators(target), url });
}

void YouTubeDownloadDialog::runYtdlp()
{
    QDir().mkpath(outDir);
    setBusy(true);
    progress->setValue(0);
    part = 0;
    lastPct = 0;
    lbStatus->setText(tr("กำลังอ่านข้อมูลคลิป..."));

    {
        QTemporaryFile tf(QDir::tempPath() + "/pthk-yt-XXXXXX.txt");
        tf.setAutoRemove(false);
        tf.open();
        printFile = tf.fileName();
    }

    proc = new QProcess(this);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("PYTHONIOENCODING", "utf-8");
    env.insert("PYTHONUTF8", "1");
    proc->setProcessEnvironment(env);
    proc->setProcessChannelMode(QProcess::MergedChannels);

    QStringList *log = new QStringList();
    connect(proc, &QProcess::readyRead, this, [this, log]() {
        static const QRegularExpression pct("\\[PCT\\]\\s*(\\d+(?:\\.\\d+)?)%");
        while (proc->canReadLine()) {
            QString line = QString::fromUtf8(proc->readLine()).trimmed();
            if (line.isEmpty())
                continue;
            QRegularExpressionMatch m = pct.match(line);
            if (m.hasMatch()) {
                int p = int(m.captured(1).toDouble());
                if (p + 50 < lastPct)
                    part++;                     // the audio stream starts after the video stream
                lastPct = p;
                progress->setValue(p);
                lbStatus->setText(part == 0 ? tr("กำลังดาวน์โหลดวิดีโอ... %1%").arg(p)
                                            : tr("กำลังดาวน์โหลดเสียง... %1%").arg(p));
                continue;
            }
            if (line.startsWith("[Merger]") || line.startsWith("[VideoConvertor]"))
                lbStatus->setText(tr("กำลังรวมภาพและเสียง..."));
            log->append(line);
            if (log->size() > 30)
                log->removeFirst();
        }
    });
    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, log](int code, QProcess::ExitStatus st) {
        proc->deleteLater();
        proc = nullptr;

        QString file;
        QFile pf(printFile);
        if (pf.open(QIODevice::ReadOnly)) {
            const QStringList lines = QString::fromUtf8(pf.readAll()).split('\n', Qt::SkipEmptyParts);
            if (!lines.isEmpty())
                file = lines.last().trimmed();
            pf.close();
        }
        QFile::remove(printFile);

        if (st == QProcess::NormalExit && code == 0 && !file.isEmpty() && QFile::exists(file)) {
            delete log;
            // the sound to AAC 256k (Windows plays it), with its own progress
            progress->setValue(0);
            lbStatus->setText(tr("กำลังแปลงเสียงให้ใส... 0%"));
            proc = YtTools::convertForWindows(this, file, [this](int pct) {
                progress->setValue(pct);
                lbStatus->setText(tr("กำลังแปลงเสียงให้ใส... %1%").arg(pct));
            }, [this](const QString &mp4) {
                proc = nullptr;
                setBusy(false);
                if (mp4.isEmpty()) {
                    lbStatus->setText(tr("แปลงเสียงไม่สำเร็จ ลองดาวน์โหลดใหม่"));
                    return;
                }
                progress->setValue(100);
                lbStatus->setText(tr("ดาวน์โหลดเสร็จ: ") + QFileInfo(mp4).fileName());
                emit downloaded(mp4, chkQueue->isChecked());
                accept();
            });
            return;
        }
        setBusy(false);

        QString err;
        for (const QString &l : *log)
            if (l.startsWith("ERROR"))
                err = l;
        delete log;
        lbStatus->setText(tr("ดาวน์โหลดไม่สำเร็จ") + (err.isEmpty() ? QString() : "\n" + err));
    });

    const QString ffmpegDir = QDir::toNativeSeparators(QFileInfo(YtTools::ffmpegPath()).absolutePath());
    QStringList args = {
        "--no-playlist", "--windows-filenames", "--no-mtime", "--newline",
        "--ffmpeg-location", ffmpegDir,
        "--progress-template", "download:[PCT]%(progress._percent_str)s",
        "--print-to-file", "after_move:filepath", QDir::toNativeSeparators(printFile),
        "-o", QDir::toNativeSeparators(outDir) + "\\%(title).120s.%(ext)s",
        edUrl->text().trimmed()
    };
    args = YtTools::formatArgs(1080) + args;       // H.264 + AAC (Windows plays it), best sound
    proc->start(YtTools::ytdlpPath(), args);
}

// ---------------------------------------------------------------------------

// ---- history ---------------------------------------------------------------

static QString dataDir()
{
    return QFileInfo(YtTools::toolsDir()).absolutePath();      // %LOCALAPPDATA%\PTHK Karaoke
}

static QString historyFile() { return dataDir() + "/youtube-history.json"; }
static QString genresFile()  { return dataDir() + "/youtube-genres.txt"; }

QVector<YtHistory::Entry> YtHistory::all()
{
    QVector<Entry> out;
    QFile f(historyFile());
    if (!f.open(QIODevice::ReadOnly))
        return out;
    const QJsonArray arr = QJsonDocument::fromJson(f.readAll()).array();
    for (const QJsonValue &v : arr) {
        const QJsonObject o = v.toObject();
        Entry e;
        e.item.id = o.value("id").toString();
        e.item.title = o.value("title").toString();
        e.item.channel = o.value("channel").toString();
        e.item.seconds = o.value("seconds").toInt();
        e.count = o.value("count").toInt();
        e.last = qint64(o.value("last").toDouble());
        if (!e.item.id.isEmpty())
            out << e;
    }
    return out;
}

static void saveHistory(const QVector<YtHistory::Entry> &list)
{
    QJsonArray arr;
    for (const YtHistory::Entry &e : list) {
        QJsonObject o;
        o["id"] = e.item.id;
        o["title"] = e.item.title;
        o["channel"] = e.item.channel;
        o["seconds"] = e.item.seconds;
        o["count"] = e.count;
        o["last"] = double(e.last);
        arr.append(o);
    }
    QDir().mkpath(dataDir());
    QFile f(historyFile());
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

void YtHistory::record(const YtItem &item)
{
    if (item.id.isEmpty())
        return;
    QVector<Entry> list = all();
    int i = 0;
    while (i < list.size() && list[i].item.id != item.id)
        i++;
    if (i == list.size()) {
        Entry e;
        e.item = item;
        list << e;
    } else if (!item.title.isEmpty()) {
        const int secs = list[i].item.seconds;
        list[i].item = item;
        if (item.seconds <= 0)
            list[i].item.seconds = secs;
    }
    list[i].count++;
    list[i].last = QDateTime::currentMSecsSinceEpoch();

    if (list.size() > 500) {        // forget the songs sung least recently
        std::sort(list.begin(), list.end(), [](const Entry &a, const Entry &b) { return a.last > b.last; });
        list.resize(500);
    }
    saveHistory(list);
}

void YtHistory::setDuration(const QString &id, int seconds)
{
    QVector<Entry> list = all();
    for (Entry &e : list)
        if (e.item.id == id && e.item.seconds != seconds) {
            e.item.seconds = seconds;
            saveHistory(list);
            return;
        }
}

QStringList YtHistory::genres()
{
    QFile f(genresFile());
    if (f.open(QIODevice::ReadOnly)) {
        QStringList list;
        for (const QString &l : QString::fromUtf8(f.readAll()).split('\n'))
            if (!l.trimmed().isEmpty())
                list << l.trimmed();
        if (!list.isEmpty())
            return list;
    }
    return { QString::fromUtf8("ลูกทุ่งฮิต"), QString::fromUtf8("เพื่อชีวิต"), QString::fromUtf8("สตริงยุค 90"),
             QString::fromUtf8("ลูกกรุง"), QString::fromUtf8("หมอลำ"), QString::fromUtf8("เพลงช้าซึ้งๆ"),
             QString::fromUtf8("เพลงสากลยุค 80 90"), QString::fromUtf8("เพลงฮิตตอนนี้") };
}

void YtHistory::setGenres(const QStringList &list)
{
    QDir().mkpath(dataDir());
    QFile f(genresFile());
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(list.join('\n').toUtf8());
}

// ---- search ----------------------------------------------------------------

static QString fmtDuration(int sec)
{
    if (sec <= 0)
        return QString();
    if (sec >= 3600)
        return QString("%1:%2:%3").arg(sec / 3600).arg(sec / 60 % 60, 2, 10, QChar('0')).arg(sec % 60, 2, 10, QChar('0'));
    return QString("%1:%2").arg(sec / 60).arg(sec % 60, 2, 10, QChar('0'));
}

static QVector<YtItem> parseEntries(const QByteArray &json)
{
    QVector<YtItem> out;
    const QJsonArray entries = QJsonDocument::fromJson(json).object().value("entries").toArray();
    for (const QJsonValue &v : entries) {
        const QJsonObject o = v.toObject();
        YtItem it;
        it.id = o.value("id").toString();
        if (it.id.length() != 11)
            continue;           // channels / playlists
        it.title = o.value("title").toString();
        it.channel = o.value("channel").toString();
        if (it.channel.isEmpty())
            it.channel = o.value("uploader").toString();
        it.seconds = int(o.value("duration").toDouble());
        out << it;
    }
    return out;
}

namespace {

// genre chips: wrap to the next line like words
class YtFlowLayout : public QLayout
{
public:
    explicit YtFlowLayout(QWidget *parent, int gap = 6) : QLayout(parent), gap(gap) { setContentsMargins(0, 0, 0, 0); }
    ~YtFlowLayout() override { while (QLayoutItem *i = takeAt(0)) delete i; }
    void addItem(QLayoutItem *i) override { items << i; }
    int count() const override { return items.size(); }
    QLayoutItem *itemAt(int i) const override { return items.value(i); }
    QLayoutItem *takeAt(int i) override { return (i >= 0 && i < items.size()) ? items.takeAt(i) : nullptr; }
    Qt::Orientations expandingDirections() const override { return {}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int w) const override { return arrange(QRect(0, 0, w, 0), false); }
    void setGeometry(const QRect &r) override { QLayout::setGeometry(r); arrange(r, true); }
    QSize sizeHint() const override { return minimumSize(); }
    QSize minimumSize() const override
    {
        QSize s;
        for (QLayoutItem *i : items)
            s = s.expandedTo(i->minimumSize());
        return s;
    }
private:
    int arrange(const QRect &r, bool apply) const
    {
        int x = r.x(), y = r.y(), lineH = 0;
        for (QLayoutItem *i : items) {
            const QSize s = i->sizeHint();
            if (x + s.width() > r.right() + 1 && lineH > 0) {
                x = r.x();
                y += lineH + gap;
                lineH = 0;
            }
            if (apply)
                i->setGeometry(QRect(QPoint(x, y), s));
            x += s.width() + gap;
            lineH = qMax(lineH, s.height());
        }
        return y + lineH - r.y();
    }
    QList<QLayoutItem *> items;
    int gap;
};

// compact song cards: thumbnail, title, YouTube badge + channel, length; "play now" and "queue" on each
class YtCardDelegate : public QStyledItemDelegate
{
public:
    std::function<void(int, bool)> onButton;   // row, true = play now
    explicit YtCardDelegate(QObject *parent) : QStyledItemDelegate(parent) {}

    static bool isSong(const QModelIndex &i) { return !i.data(Qt::UserRole).toString().isEmpty(); }
    // "play now" above "queue" at the right, with their words (owner 2026-12-08: liked these better
    // than round icon buttons)
    static constexpr int kBtnW = 104, kBtnH = 32;
    static QRect card(const QRect &r) { return r.adjusted(4, 4, -8, -4); }
    static QRect playRect(const QRect &r) { const QRect c = card(r); return QRect(c.right() - 10 - kBtnW, c.center().y() - kBtnH - 3, kBtnW, kBtnH); }
    static QRect queueRect(const QRect &r) { const QRect c = card(r); return QRect(c.right() - 10 - kBtnW, c.center().y() + 3, kBtnW, kBtnH); }

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &i) const override
    {
        return QSize(0, isSong(i) ? 106 : 42);
    }

    // a name in at most two lines, the second cut with "..."
    static QStringList twoLines(const QString &text, const QFont &font, int width)
    {
        QStringList out;
        QTextLayout tl(text, font);
        tl.beginLayout();
        int pos = 0;
        for (int n = 0; n < 2; ++n) {
            QTextLine line = tl.createLine();
            if (!line.isValid())
                break;
            line.setLineWidth(width);
            if (n == 1) {
                out << QFontMetrics(font).elidedText(text.mid(pos), Qt::ElideRight, width);
                break;
            }
            out << text.mid(pos, line.textLength()).trimmed();
            pos += line.textLength();
        }
        tl.endLayout();
        if (out.size() == 2 && out.at(1).isEmpty())
            out.removeLast();
        return out;
    }

    void paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &i) const override
    {
        p->save();
        p->setRenderHint(QPainter::Antialiasing, true);
        p->setRenderHint(QPainter::SmoothPixmapTransform, true);
        const QStringList lines = i.data(Qt::DisplayRole).toString().split('\n');
        const QFont f = o.font;
        if (!isSong(i)) {               // section header or "loading"
            const bool wait = i.data(Qt::UserRole + 9).toString() == "wait";
            QFont hf = f;
            hf.setBold(!wait);
            if (!wait)
                hf.setPointSizeF(f.pointSizeF() + 2);
            p->setFont(hf);
            int x = o.rect.left() + 8;
            if (!wait) {                // a bar in front of the section name
                QLinearGradient g(0, o.rect.top(), 0, o.rect.bottom());
                g.setColorAt(0, QColor("#8b5cf6"));
                g.setColorAt(1, QColor("#d946ef"));
                p->setPen(Qt::NoPen);
                p->setBrush(g);
                p->drawRoundedRect(QRectF(x, o.rect.center().y() - 10, 4, 20), 2, 2);
                x += 12;
            }
            p->setPen(wait ? QColor("#94a3b8") : QColor("#ede9fe"));
            const QRect tr(x, o.rect.top(), o.rect.right() - 8 - x, o.rect.height());
            p->drawText(tr, Qt::AlignLeft | Qt::AlignVCenter,
                        QFontMetrics(hf).elidedText(lines.join("  "), Qt::ElideRight, tr.width()));
            p->restore();
            return;
        }

        const QRect c = card(o.rect);
        const bool sel = o.state & QStyle::State_Selected;
        const bool hover = o.state & QStyle::State_MouseOver;
        p->setPen(QPen(sel ? QColor("#8b5cf6") : QColor("#2a3552"), sel ? 1.5 : 1.0));
        p->setBrush(sel ? QColor("#262f4d") : hover ? QColor("#1f2741") : QColor("#192036"));
        p->drawRoundedRect(QRectF(c).adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);

        // thumbnail
        const QRect th(c.left() + 9, c.center().y() - 40, 144, 81);
        QPainterPath clip;
        clip.addRoundedRect(QRectF(th), 8, 8);
        p->save();
        p->setClipPath(clip);
        p->fillRect(th, QColor("#0b0f1c"));
        const QIcon icon = qvariant_cast<QIcon>(i.data(Qt::DecorationRole));
        if (!icon.isNull()) {
            const QPixmap pm = icon.pixmap(QSize(320, 180));
            if (!pm.isNull()) {
                QRect pr(QPoint(0, 0), pm.size().scaled(th.size(), Qt::KeepAspectRatioByExpanding));
                pr.moveCenter(th.center());
                p->drawPixmap(pr, pm);
            }
        }
        p->restore();

        const int tx = th.right() + 14;
        const int tw = playRect(o.rect).left() - 14 - tx;
        const QString channel = i.data(Qt::UserRole + 2).toString();
        const bool local = i.data(Qt::UserRole).toString().startsWith("file:");

        // title
        QFont tf = f;
        tf.setBold(true);
        tf.setPointSizeF(f.pointSizeF() + 1);
        const QFontMetrics tfm(tf);
        const QStringList name = twoLines(lines.value(0), tf, tw);
        QFont bf0 = f;
        bf0.setPointSizeF(qMax(7.5, f.pointSizeF() - 1.5));
        QFont sf0 = f;
        sf0.setPointSizeF(qMax(8.0, f.pointSizeF() - 0.5));
        const int blockH = name.size() * tfm.height() + 6 + QFontMetrics(bf0).height() + 2 + 4 + QFontMetrics(sf0).height();
        p->setFont(tf);
        p->setPen(QColor("#f8fafc"));
        int y = c.center().y() - blockH / 2;
        for (const QString &ln : name) {
            p->drawText(QRect(tx, y, tw, tfm.height()), Qt::AlignLeft | Qt::AlignVCenter, ln);
            y += tfm.height();
        }
        const QRect ttl(tx, y - tfm.height(), tw, tfm.height());

        // badge + channel
        QFont bf = bf0;
        bf.setBold(true);
        const QFontMetrics bfm(bf);
        const QString badge = local ? QString::fromUtf8("ในเครื่อง") : QString::fromUtf8("\xE2\x96\xB6 YouTube");
        const QRect br(tx, ttl.bottom() + 6, bfm.horizontalAdvance(badge) + 12, bfm.height() + 2);
        p->setPen(Qt::NoPen);
        p->setBrush(local ? QColor("#0f766e") : QColor("#dc2626"));
        p->drawRoundedRect(QRectF(br), 4, 4);
        p->setFont(bf);
        p->setPen(Qt::white);
        p->drawText(br, Qt::AlignCenter, badge);

        QFont sf = sf0;
        const QFontMetrics sfm(sf);
        p->setFont(sf);
        p->setPen(QColor("#cbd5e1"));
        if (!local) {
            const QRect cr(br.right() + 6, br.top(), tx + tw - br.right() - 6, br.height());
            p->drawText(cr, Qt::AlignLeft | Qt::AlignVCenter, sfm.elidedText(channel, Qt::ElideRight, cr.width()));
        }

        // length, times sung, size ...
        QString rest = lines.value(1);
        if (rest.startsWith(channel))
            rest = rest.mid(channel.length());
        rest = rest.simplified();
        p->setPen(QColor("#94a3b8"));
        const QRect rr(tx, br.bottom() + 4, tw, sfm.height());
        p->drawText(rr, Qt::AlignLeft | Qt::AlignVCenter, sfm.elidedText(rest, Qt::ElideRight, tw));

        const QAbstractItemView *view = qobject_cast<const QAbstractItemView *>(o.widget);
        const QPoint mouse = (view && hover) ? view->viewport()->mapFromGlobal(QCursor::pos()) : QPoint(-1, -1);
        drawButton(p, playRect(o.rect), QString::fromUtf8("\xE2\x96\xB6 เล่นทันที"), false, playRect(o.rect).contains(mouse), f);
        drawButton(p, queueRect(o.rect), QString::fromUtf8("+ เพิ่มคิว"), true, queueRect(o.rect).contains(mouse), f);
        p->restore();
    }

    bool helpEvent(QHelpEvent *e, QAbstractItemView *view, const QStyleOptionViewItem &o, const QModelIndex &i) override
    {
        if (isSong(i) && e->type() == QEvent::ToolTip) {
            if (playRect(o.rect).contains(e->pos())) {
                QToolTip::showText(e->globalPos(), QString::fromUtf8("เล่นทันที"), view);
                return true;
            }
            if (queueRect(o.rect).contains(e->pos())) {
                QToolTip::showText(e->globalPos(), QString::fromUtf8("เพิ่มเข้าคิว"), view);
                return true;
            }
        }
        return QStyledItemDelegate::helpEvent(e, view, o, i);
    }

    bool editorEvent(QEvent *e, QAbstractItemModel *m, const QStyleOptionViewItem &o, const QModelIndex &i) override
    {
        if (isSong(i) && (e->type() == QEvent::MouseButtonPress || e->type() == QEvent::MouseButtonRelease
                          || e->type() == QEvent::MouseButtonDblClick)) {
            const QPoint pos = static_cast<QMouseEvent *>(e)->pos();
            const bool play = playRect(o.rect).contains(pos);
            if (play || queueRect(o.rect).contains(pos)) {
                if (e->type() == QEvent::MouseButtonRelease && onButton)
                    onButton(i.row(), play);
                return true;
            }
        }
        return QStyledItemDelegate::editorEvent(e, m, o, i);
    }

private:
    static void drawButton(QPainter *p, const QRect &r, const QString &text, bool primary, bool hot, QFont f)
    {
        if (primary) {
            QLinearGradient g(r.topLeft(), r.topRight());
            g.setColorAt(0, hot ? QColor("#8b5cf6") : QColor("#7c3aed"));
            g.setColorAt(1, hot ? QColor("#e879f9") : QColor("#c026d3"));
            p->setBrush(g);
            p->setPen(Qt::NoPen);
        } else {
            p->setBrush(hot ? QColor("#2e3858") : QColor("#232c45"));
            p->setPen(QPen(hot ? QColor("#8b5cf6") : QColor("#3b4a6e"), 1));
        }
        p->drawRoundedRect(QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
        f.setBold(true);
        f.setPointSizeF(qMax(7.5, f.pointSizeF() - 1));
        p->setFont(f);
        p->setPen(Qt::white);
        p->drawText(r, Qt::AlignCenter, text);
    }
};

} // namespace

YouTubeSearchDialog::YouTubeSearchDialog(QWidget *parent, const YtItem &seedItem)
    : QDialog(parent), seed(seedItem)
{
    setWindowTitle(tr("ค้นหาเพลงจาก YouTube"));
    // taller than before and a little wider (560 x 760 was small; 60 % of the screen was too wide,
    // owner 2026-12-08), or the size it was left at
    {
        QScreen *sc = parent ? parent->screen() : screen();
        const QRect ag = sc ? sc->availableGeometry() : QRect(0, 0, 1920, 1040);
        QSize want(qBound(620, int(ag.width() * 0.36), 760), qBound(600, int(ag.height() * 0.85), 1000));
        const QSize kept = QSettings(Config::CONFIG_APP_FILE_PATH, QSettings::IniFormat).value("YouTube/WindowSize").toSize();
        if (kept.isValid())
            want = kept.boundedTo(ag.size()).expandedTo(QSize(640, 480));
        resize(want);
    }
    QFont df = font();
    df.setPointSizeF(10.5);
    setFont(df);
    setStyleSheet(
        "QDialog { background: #0f1426; color: #e5e7eb; }"
        "QLineEdit { background: #1a2135; border: 1px solid #2e3a5a; border-radius: 9px;"
        "  padding: 4px 10px; color: #f1f5f9; selection-background-color: #7c3aed; }"
        "QLineEdit:focus { border-color: #8b5cf6; }"
        "QPushButton { background: #1e263c; border: 1px solid #33405f; border-radius: 8px;"
        "  color: #e2e8f0; padding: 4px 12px; }"
        "QPushButton:hover { background: #28324d; border-color: #8b5cf6; }"
        "QPushButton#primary { background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #7c3aed, stop:1 #c026d3);"
        "  border: none; color: white; font-weight: bold; }"
        "QPushButton#chip { border-radius: 15px; padding: 3px 14px; background: #1a2135; }"
        "QPushButton#chipHot { border-radius: 15px; padding: 3px 14px; border: none; color: white; font-weight: bold;"
        "  background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #7c3aed, stop:1 #c026d3); }"
        "QPushButton#chipIcon { border-radius: 15px; padding: 0px; background: transparent; border: 1px dashed #4b5b85;"
        "  color: #a5b4fc; font-size: 15px; }"
        "QPushButton#chipIcon:hover { border-style: solid; border-color: #8b5cf6; color: white; }"
        "QListWidget { background: transparent; border: none; outline: none; }"
        "QCheckBox { color: #cbd5e1; }"
        "QLabel { color: #94a3b8; }"
        "QScrollBar:vertical { background: transparent; width: 8px; margin: 2px; }"
        "QScrollBar::handle:vertical { background: #3b4766; border-radius: 4px; min-height: 30px; }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }"
        "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }");
    thumbDir = QDir::tempPath() + "/pthk-yt-thumbs";
    QDir().mkpath(thumbDir);

    if (seed.id.isEmpty()) {        // follow the song sung last
        const QVector<YtHistory::Entry> h = YtHistory::all();
        qint64 last = 0;
        for (const YtHistory::Entry &e : h)
            if (e.last > last) {
                last = e.last;
                seed = e.item;
            }
    }

    edSearch = new QLineEdit(this);
    edSearch->setPlaceholderText(tr("พิมพ์ชื่อเพลง หรือชื่อนักร้อง"));
    edSearch->setClearButtonEnabled(true);
    edSearch->setMinimumHeight(40);
    QFont f = edSearch->font();
    f.setPointSizeF(f.pointSizeF() + 1.5);
    edSearch->setFont(f);
    QPushButton *btnSearch = new QPushButton(tr("ค้นหา"), this);
    btnSearch->setObjectName("primary");
    btnSearch->setAutoDefault(false);
    btnSearch->setMinimumSize(96, 40);
    chkKaraoke = new QCheckBox(tr("เฉพาะคาราโอเกะ"), this);
    chkKaraoke->setChecked(true);

    genreBox = new QWidget(this);
    genreGrid = new YtFlowLayout(genreBox, 6);
    buildGenreButtons();

    list = new QListWidget(this);
    list->setIconSize(QSize(320, 180));
    list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    list->verticalScrollBar()->setSingleStep(26);
    list->setMouseTracking(true);
    list->viewport()->setAttribute(Qt::WA_Hover);
    YtCardDelegate *cards = new YtCardDelegate(list);
    list->setItemDelegate(cards);

    lbStatus = new QLabel(this);
    lbStatus->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

    QPushButton *btnSave = new QPushButton(tr("ดาวน์โหลดเก็บไว้"), this);
    QPushButton *btnClose = new QPushButton(tr("ปิด"), this);
    for (QPushButton *b : { btnSave, btnClose }) {
        b->setAutoDefault(false);
        b->setMinimumHeight(34);
    }

    QHBoxLayout *top = new QHBoxLayout();
    top->setSpacing(8);
    top->addWidget(edSearch, 1);
    top->addWidget(btnSearch);

    QHBoxLayout *bottom = new QHBoxLayout();
    bottom->addWidget(lbStatus, 1);
    bottom->addWidget(btnSave);
    bottom->addWidget(btnClose);

    QVBoxLayout *v = new QVBoxLayout(this);
    v->setContentsMargins(12, 12, 12, 10);
    v->setSpacing(8);
    v->addLayout(top);
    v->addWidget(chkKaraoke);
    v->addWidget(genreBox);
    v->addWidget(list, 1);
    v->addLayout(bottom);

    auto play = [this]() {
        YtItem it = currentItem();
        if (it.id.isEmpty())
            return;
        emit playNow(it);
        accept();
    };
    auto queue = [this]() {
        YtItem it = currentItem();
        if (it.id.isEmpty())
            return;
        emit addToQueue(it);
        lbStatus->setText(tr("เพิ่มเข้าคิวแล้ว: ") + it.title);
    };
    cards->onButton = [this, play, queue](int row, bool now) {
        list->setCurrentRow(row);
        if (now)
            QTimer::singleShot(0, this, play);   // not inside the list's own mouse handler
        else
            queue();
    };
    connect(btnSearch, &QPushButton::clicked, this, &YouTubeSearchDialog::search);
    connect(edSearch, &QLineEdit::returnPressed, this, &YouTubeSearchDialog::search);
    connect(list, &QListWidget::itemActivated, this, play);
    connect(btnSave, &QPushButton::clicked, this, [this]() {
        YtItem it = currentItem();
        if (!it.id.isEmpty())
            emit downloadRequested("https://www.youtube.com/watch?v=" + it.id);
    });
    connect(btnClose, &QPushButton::clicked, this, &QDialog::reject);

    showHome();
}

YouTubeSearchDialog::~YouTubeSearchDialog()
{
    QSettings(Config::CONFIG_APP_FILE_PATH, QSettings::IniFormat).setValue("YouTube/WindowSize", size());
    pendingThumbs.clear();
    pendingLocalThumbs.clear();
    // Search, suggestions and thumbnail downloads may still run (a song is usually picked before
    // all thumbnails arrive). Cut them off first: a "finished" handler running while this dialog
    // is torn down wrote into the already deleted list and crashed the program a little later.
    for (QProcess *p : findChildren<QProcess *>()) {
        p->disconnect();
        p->kill();
    }
}

void YouTubeSearchDialog::buildGenreButtons()
{
    while (QLayoutItem *li = genreGrid->takeAt(0)) {
        delete li->widget();
        delete li;
    }
    QStringList names = YtHistory::genres();
    auto place = [this](QPushButton *b) {
        b->setAutoDefault(false);
        if (b->objectName().isEmpty())
            b->setObjectName("chip");
        b->setFixedHeight(32);
        b->setCursor(Qt::PointingHandCursor);
        genreGrid->addWidget(b);
    };

    QPushButton *home = new QPushButton(tr("หน้าแรก"), genreBox);
    connect(home, &QPushButton::clicked, this, [this]() {
        edSearch->clear();
        showHome();
    });
    place(home);
    bool hasLocalButton = false;
    for (const QString &g : names) {
        QPushButton *b = new QPushButton(g, genreBox);
        if (g.contains(QStringLiteral("ดาวน์โหลด"))) {
            // a "downloaded" button lists the clips on this computer instead of searching YouTube
            hasLocalButton = true;
            b->setToolTip(tr("วิดีโอที่ดาวน์โหลดไว้ในเครื่อง (พิมพ์ชื่อในช่องค้นหาก่อนเพื่อกรองได้)"));
            connect(b, &QPushButton::clicked, this, &YouTubeSearchDialog::showLocalVideos);
        } else {
            connect(b, &QPushButton::clicked, this, [this, g]() {
                edSearch->setText(g);
                search();
            });
        }
        place(b);
    }
    if (!hasLocalButton) {
        QPushButton *b = new QPushButton(tr("วิดีโอดาวน์โหลด"), genreBox);
        b->setToolTip(tr("วิดีโอที่ดาวน์โหลดไว้ในเครื่อง (พิมพ์ชื่อในช่องค้นหาก่อนเพื่อกรองได้)"));
        connect(b, &QPushButton::clicked, this, &YouTubeSearchDialog::showLocalVideos);
        place(b);
    }
    QPushButton *rnd = new QPushButton(tr("สุ่มเพลง"), genreBox);
    rnd->setToolTip(tr("สุ่มจากเพลงที่เคยร้องและเพลงแนะนำ แล้วเพิ่มเข้าคิว"));
    rnd->setObjectName("chipHot");
    connect(rnd, &QPushButton::clicked, this, &YouTubeSearchDialog::pickRandom);
    place(rnd);
    QPushButton *edit = new QPushButton(genreBox);
    {   // a pencil, drawn (the pencil character is missing from the fonts of some PCs)
        const qreal dpr = devicePixelRatioF();
        QPixmap pm(QSize(18, 18) * dpr);
        pm.setDevicePixelRatio(dpr);
        pm.fill(Qt::transparent);
        QPainter pp(&pm);
        pp.setRenderHint(QPainter::Antialiasing);
        pp.translate(9, 9);
        pp.rotate(45);
        pp.setPen(Qt::NoPen);
        pp.setBrush(QColor("#c4b5fd"));
        pp.drawRoundedRect(QRectF(-2.6, -8, 5.2, 11.5), 1.2, 1.2);    // body
        QPainterPath tip;
        tip.moveTo(-2.6, 4.5);
        tip.lineTo(2.6, 4.5);
        tip.lineTo(0, 8.5);
        tip.closeSubpath();
        pp.drawPath(tip);
        pp.end();
        edit->setIcon(QIcon(pm));
        edit->setIconSize(QSize(18, 18));
    }
    edit->setToolTip(tr("แก้ไขปุ่มแนวเพลง (เพิ่ม / ลบ / เปลี่ยน)"));
    edit->setObjectName("chipIcon");
    edit->setFixedWidth(40);
    connect(edit, &QPushButton::clicked, this, &YouTubeSearchDialog::editGenres);
    place(edit);
}

void YouTubeSearchDialog::editGenres()
{
    bool ok = false;
    const QString text = QInputDialog::getMultiLineText(this, tr("ปุ่มแนวเพลง"),
            tr("หนึ่งบรรทัดต่อหนึ่งปุ่ม (กดปุ่มแล้วจะค้นหาคำนั้น เช่น ชื่อนักร้อง หรือแนวเพลง)"),
            YtHistory::genres().join('\n'), &ok);
    if (!ok)
        return;
    QStringList list;
    for (const QString &l : text.split('\n'))
        if (!l.trimmed().isEmpty())
            list << l.trimmed();
    YtHistory::setGenres(list);
    buildGenreButtons();
}

void YouTubeSearchDialog::keyPressEvent(QKeyEvent *e)
{
    if ((e->key() == Qt::Key_Plus || e->key() == Qt::Key_Equal) && !edSearch->hasFocus()) {
        YtItem it = currentItem();
        if (!it.id.isEmpty()) {
            emit addToQueue(it);
            lbStatus->setText(tr("เพิ่มเข้าคิวแล้ว: ") + it.title);
        }
        return;
    }
    if (e->key() == Qt::Key_Down && edSearch->hasFocus() && list->count() > 0) {
        list->setFocus();
        for (int i = 0; i < list->count(); i++)
            if (list->item(i)->flags() & Qt::ItemIsSelectable) {
                list->setCurrentRow(i);
                break;
            }
        return;
    }
    QDialog::keyPressEvent(e);
}

YtItem YouTubeSearchDialog::currentItem() const
{
    YtItem it;
    QListWidgetItem *li = list->currentItem();
    if (!li)
        return it;
    it.id = li->data(Qt::UserRole).toString();
    it.title = li->data(Qt::UserRole + 1).toString();
    it.channel = li->data(Qt::UserRole + 2).toString();
    it.seconds = li->data(Qt::UserRole + 3).toInt();
    return it;
}

void YouTubeSearchDialog::addHeader(const QString &text)
{
    QListWidgetItem *h = new QListWidgetItem(text, list);
    h->setFlags(Qt::NoItemFlags);
    QFont f = list->font();
    f.setBold(true);
    f.setPointSize(f.pointSize() + 1);
    h->setFont(f);
    h->setForeground(QColor(0x3a, 0x7b, 0xd5));
    h->setSizeHint(QSize(0, 32));
}

QListWidgetItem *YouTubeSearchDialog::addSong(const YtItem &it, const QString &extra)
{
    QString line2 = it.channel;
    if (it.seconds > 0)
        line2 += "   " + fmtDuration(it.seconds);
    if (!extra.isEmpty())
        line2 += "   " + extra;
    QListWidgetItem *li = new QListWidgetItem(it.title + "\n" + line2, list);
    li->setData(Qt::UserRole, it.id);
    li->setData(Qt::UserRole + 1, it.title);
    li->setData(Qt::UserRole + 2, it.channel);
    li->setData(Qt::UserRole + 3, it.seconds);
    li->setSizeHint(QSize(0, 78));
    QPixmap ph(160, 90);
    ph.fill(QColor(40, 40, 40));
    li->setIcon(QIcon(ph));
    loadThumb(it.id);
    return li;
}

// home page: sung lately, sung most, then YouTube's Mix after the seed song
void YouTubeSearchDialog::showHome()
{
    if (proc) {
        proc->disconnect(this);
        proc->kill();
    }
    homeMode = true;
    pendingThumbs.clear();
    list->clear();

    QVector<YtHistory::Entry> h = YtHistory::all();
    QSet<QString> shown;
    if (!h.isEmpty()) {
        std::sort(h.begin(), h.end(), [](const YtHistory::Entry &a, const YtHistory::Entry &b) { return a.last > b.last; });
        addHeader(tr("ร้องล่าสุด"));
        for (int i = 0; i < h.size() && i < 8; i++) {
            addSong(h[i].item, tr("ร้อง %1 ครั้ง").arg(h[i].count));
            shown.insert(h[i].item.id);
        }
        std::sort(h.begin(), h.end(), [](const YtHistory::Entry &a, const YtHistory::Entry &b) {
            return a.count != b.count ? a.count > b.count : a.last > b.last; });
        QVector<YtHistory::Entry> often;
        for (const YtHistory::Entry &e : h)
            if (e.count > 1 && !shown.contains(e.item.id) && often.size() < 8)
                often << e;
        if (!often.isEmpty()) {
            addHeader(tr("ร้องบ่อย"));
            for (const YtHistory::Entry &e : often)
                addSong(e.item, tr("ร้อง %1 ครั้ง").arg(e.count));
        }
    } else {
        addHeader(tr("ยังไม่มีเพลงที่เคยร้องจาก YouTube  -  ลองกดปุ่มแนวเพลงด้านบน หรือพิมพ์ชื่อเพลง"));
    }

    addHeader(seed.id.isEmpty() ? tr("เพลงฮิตแนะนำ")
                                : tr("เพลงต่อไป  (แนะนำต่อจาก \"%1\")").arg(seed.title.left(60)));
    QListWidgetItem *wait = new QListWidgetItem(tr("กำลังโหลดเพลงแนะนำ..."), list);
    wait->setFlags(Qt::NoItemFlags);
    wait->setData(Qt::UserRole + 9, "wait");

    lbStatus->setText(tr("Enter = เล่น (ถ้ามีเพลงเล่นอยู่จะต่อคิว)    + = เพิ่มเข้าคิว"));
    for (int i = 0; i < list->count(); i++)
        if (list->item(i)->flags() & Qt::ItemIsSelectable) {
            list->setCurrentRow(i);
            break;
        }
    edSearch->setFocus();
    loadSuggestions();
}

QProcess *YouTubeSearchDialog::startYtdlp(const QStringList &args)
{
    QProcess *p = new QProcess(this);
    setLowPriorityProcess(p);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("PYTHONIOENCODING", "utf-8");
    env.insert("PYTHONUTF8", "1");
    p->setProcessEnvironment(env);
    p->start(YtTools::ytdlpPath(), args);
    return p;
}

void YouTubeSearchDialog::loadSuggestions()
{
    auto setWaitText = [this](const QString &t) {
        for (int i = 0; i < list->count(); i++)
            if (list->item(i)->data(Qt::UserRole + 9).toString() == "wait")
                list->item(i)->setText(t);
    };
    if (YtTools::ytdlpPath().isEmpty()) {
        setWaitText(tr("(เพลงแนะนำจะแสดงหลังค้นหาเพลงครั้งแรก)"));
        return;
    }
    if (!suggestions.isEmpty()) {       // already loaded in this dialog
        for (int i = list->count() - 1; i >= 0; i--)
            if (list->item(i)->data(Qt::UserRole + 9).toString() == "wait")
                delete list->takeItem(i);
        for (const YtItem &it : suggestions)
            addSong(it);
        return;
    }
    if (mixProc)
        return;

    // YouTube's own "Mix" of songs like the seed song; without a seed, a search for hits
    const QStringList args = seed.id.isEmpty()
        ? QStringList { "--flat-playlist", "-J", "--no-warnings", "ytsearch25:" + QString::fromUtf8("เพลงฮิต คาราโอเกะ") }
        : QStringList { "--flat-playlist", "-J", "--no-warnings", "--playlist-end", "26",
                        "https://www.youtube.com/watch?v=" + seed.id + "&list=RD" + seed.id };
    mixProc = startYtdlp(args);
    connect(mixProc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this, [this, setWaitText](int, QProcess::ExitStatus) {
        const QByteArray out = mixProc->readAllStandardOutput();
        mixProc->deleteLater();
        for (const YtItem &it : parseEntries(out))
            if (it.id != seed.id)
                suggestions << it;
        if (!homeMode)
            return;
        if (suggestions.isEmpty()) {
            setWaitText(tr("(โหลดเพลงแนะนำไม่ได้ ตรวจสอบอินเทอร์เน็ต)"));
            return;
        }
        loadSuggestions();
    });
}

void YouTubeSearchDialog::pickRandom()
{
    QVector<YtItem> pool = suggestions;
    for (const YtHistory::Entry &e : YtHistory::all())
        pool << e.item;
    for (int i = pool.size() - 1; i >= 0; i--)
        if (pool[i].id == seed.id && pool.size() > 1)
            pool.remove(i);
    if (pool.isEmpty()) {
        lbStatus->setText(tr("ยังไม่มีเพลงให้สุ่ม ลองค้นหาหรือร้องสักเพลงก่อน"));
        return;
    }
    const YtItem it = pool[QRandomGenerator::global()->bounded(pool.size())];
    emit playNow(it);       // plays when nothing is playing, else joins the queue
    lbStatus->setText(tr("สุ่มได้: %1  (กดอีกครั้งเพื่อสุ่มเพิ่ม)").arg(it.title));
}

// yt-dlp.exe is needed for the search (ffmpeg only for downloads)
bool YouTubeSearchDialog::ensureYtdlp()
{
    if (!YtTools::ytdlpPath().isEmpty())
        return true;
    int r = QMessageBox::question(this, windowTitle(),
                tr("ครั้งแรกต้องดาวน์โหลดตัวช่วยค้นหา yt-dlp (ประมาณ 18 MB, ครั้งเดียว)\n"
                   "จาก github.com/yt-dlp/yt-dlp ดาวน์โหลดเลยไหม?"));
    if (r != QMessageBox::Yes)
        return false;

    QDir().mkpath(YtTools::toolsDir());
    const QString part = YtTools::toolsDir() + "/yt-dlp.exe.part";
    QProgressDialog pd(tr("กำลังดาวน์โหลด yt-dlp..."), QString(), 0, 0, this);
    pd.setWindowModality(Qt::WindowModal);
    pd.setMinimumDuration(0);
    pd.show();
    QProcess curl;
    curl.start("curl.exe", { "-L", "--fail", "-s", "-o", QDir::toNativeSeparators(part), YTDLP_URL });
    while (!curl.waitForFinished(100))
        QApplication::processEvents();
    pd.close();
    if (curl.exitStatus() != QProcess::NormalExit || curl.exitCode() != 0) {
        QFile::remove(part);
        QMessageBox::warning(this, windowTitle(), tr("ดาวน์โหลดไม่สำเร็จ ตรวจสอบอินเทอร์เน็ตแล้วลองใหม่"));
        return false;
    }
    QFile::rename(part, YtTools::toolsDir() + "/yt-dlp.exe");
    return !YtTools::ytdlpPath().isEmpty();
}

void YouTubeSearchDialog::search()
{
    QString q = edSearch->text().trimmed();
    if (q.isEmpty()) {
        showHome();
        return;
    }
    if (!ensureYtdlp())
        return;
    if (chkKaraoke->isChecked() && !q.contains(QString::fromUtf8("คาราโอเกะ")) && !q.contains("karaoke", Qt::CaseInsensitive))
        q += QString::fromUtf8(" คาราโอเกะ");

    if (proc) {
        proc->disconnect(this);
        proc->kill();
    }
    homeMode = false;
    pendingThumbs.clear();
    list->clear();
    lbStatus->setText(tr("กำลังค้นหา \"%1\" ...").arg(q));

    proc = startYtdlp({ "--flat-playlist", "-J", "--no-warnings", "ytsearch20:" + q });
    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this, [this](int, QProcess::ExitStatus) {
        const QByteArray out = proc->readAllStandardOutput();
        proc->deleteLater();
        for (const YtItem &it : parseEntries(out))
            addSong(it);
        if (list->count() == 0) {
            lbStatus->setText(tr("ไม่พบเพลง หรือเชื่อมต่อ YouTube ไม่ได้"));
            return;
        }
        lbStatus->setText(tr("พบ %1 เพลง    Enter = เล่น (ถ้ามีเพลงเล่นอยู่จะต่อคิว)    + = เพิ่มเข้าคิว").arg(list->count()));
        list->setCurrentRow(0);
        list->setFocus();
    });
}

// thumbnails with Windows' curl.exe (Qt's own HTTPS would need the OpenSSL DLLs)
// The clips downloaded to this computer (newest first), filtered by the search text.
void YouTubeSearchDialog::showLocalVideos()
{
    if (proc) {
        proc->disconnect(this);
        proc->kill();
    }
    homeMode = false;
    pendingThumbs.clear();
    pendingLocalThumbs.clear();
    list->clear();
    QDir dir(localDir);
    if (localDir.isEmpty() || !dir.exists()) {
        lbStatus->setText(tr("ยังไม่มีโฟลเดอร์วิดีโอดาวน์โหลด"));
        return;
    }
    const QString filter = edSearch->text().trimmed();
    const QFileInfoList files = dir.entryInfoList({ "*.mp4", "*.mkv", "*.webm", "*.mov", "*.avi" },
                                                  QDir::Files, QDir::Time);
    QPixmap ph(160, 90);
    ph.fill(QColor(30, 60, 90));
    int n = 0;
    for (const QFileInfo &fi : files) {
        const QString title = fi.completeBaseName();
        if (!filter.isEmpty() && !title.contains(filter, Qt::CaseInsensitive))
            continue;
        // AI vocal cut: ready (the whole song), or how much of it is separated (see AiStems.h)
        QString aiText;
        if (QFile::exists(fi.absoluteFilePath() + ".ai.wav")) {
            aiText = tr("   ✓ AI ตัดเสียงร้องพร้อม");
        } else {
            QFile map(fi.absoluteFilePath() + ".ai.part.map");
            if (map.open(QIODevice::ReadOnly)) {
                const QByteArray head = map.read(64);
                int nWin = 0;
                if (head.size() == 64 && head.startsWith("PTHKSTM1"))
                    std::memcpy(&nWin, head.constData() + 16, 4);
                if (nWin > 0 && nWin < 100000) {
                    const QByteArray done = map.read(nWin);
                    const int made = int(done.size() - done.count(char(0)));
                    aiText = tr("   AI แยกเสียงร้องแล้ว %1%").arg(made * 100 / nWin);
                }
            }
        }
        QListWidgetItem *li = new QListWidgetItem(title + "\n" + tr("ในเครื่อง") + "   "
                                                  + QString::number(fi.size() / (1024 * 1024)) + " MB"
                                                  + aiText, list);
        li->setData(Qt::UserRole, "file:" + fi.absoluteFilePath());
        li->setData(Qt::UserRole + 1, title);
        li->setData(Qt::UserRole + 2, tr("ในเครื่อง"));
        li->setData(Qt::UserRole + 3, 0);
        li->setSizeHint(QSize(0, 78));
        const QString thumb = localThumbFile(fi.absoluteFilePath());
        QPixmap pm;
        if (QFile::exists(thumb) && pm.load(thumb)) {
            li->setIcon(QIcon(pm.scaled(160, 90, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
        } else {
            li->setIcon(QIcon(ph));
            pendingLocalThumbs << fi.absoluteFilePath();
        }
        ++n;
    }
    pumpLocalThumbs();
    lbStatus->setText(n ? tr("วิดีโอที่ดาวน์โหลดไว้ %1 เพลง").arg(n)
                        : tr("ไม่พบวิดีโอที่ดาวน์โหลดไว้") + (filter.isEmpty() ? QString() : tr(" ที่ตรงกับ \"%1\"").arg(filter)));
    if (list->count() > 0)
        list->setCurrentRow(0);
}

// A picture of a clip on disk, kept in the thumbnail folder (named after the file, its time and
// size, so a replaced file gets a new one)
QString YouTubeSearchDialog::localThumbFile(const QString &video) const
{
    const QFileInfo fi(video);
    const QByteArray key = (fi.absoluteFilePath().toLower() + "|" + QString::number(fi.lastModified().toSecsSinceEpoch())
                            + "|" + QString::number(fi.size())).toUtf8();
    return thumbDir + "/local-" + QString::fromLatin1(QCryptographicHash::hash(key, QCryptographicHash::Md5).toHex()) + ".jpg";
}

// One frame of each downloaded clip (15 s in, or the first one for short clips), made with ffmpeg
// two at a time at low priority, then shown in the list
void YouTubeSearchDialog::pumpLocalThumbs()
{
    const QString ffmpeg = YtTools::ffmpegPath();
    if (ffmpeg.isEmpty())
        return;
    while (activeThumbs < 2 && !pendingLocalThumbs.isEmpty()) {
        const QString video = pendingLocalThumbs.takeFirst();
        const QString file = localThumbFile(video);
        activeThumbs++;
        auto run = std::make_shared<std::function<void(bool)>>();
        *run = [this, ffmpeg, video, file, run](bool fromStart) {
            QProcess *p = new QProcess(this);
            setLowPriorityProcess(p);
            connect(p, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
                    [this, p, video, file, run, fromStart](int code, QProcess::ExitStatus) {
                p->deleteLater();
                if ((code != 0 || !QFile::exists(file)) && !fromStart) {
                    (*run)(true);                   // shorter than 15 s: the first frame
                    return;
                }
                *run = nullptr;                     // done with it (it held itself)
                activeThumbs--;
                QPixmap pm;
                if (QFile::exists(file) && pm.load(file)) {
                    pm = pm.scaled(160, 90, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                    for (int i = 0; i < list->count(); i++)
                        if (list->item(i)->data(Qt::UserRole).toString() == "file:" + video)
                            list->item(i)->setIcon(QIcon(pm));
                }
                pumpLocalThumbs();
            });
            p->start(ffmpeg, { "-v", "error", "-y", "-ss", fromStart ? "0" : "15", "-i", QDir::toNativeSeparators(video),
                               "-frames:v", "1", "-vf", "scale=320:-2", "-q:v", "4", QDir::toNativeSeparators(file) });
        };
        (*run)(false);
    }
}

void YouTubeSearchDialog::loadThumb(const QString &id)
{
    const QString file = thumbDir + "/" + id + ".jpg";
    if (QFile::exists(file)) {
        QPixmap pm(file);
        if (!pm.isNull()) {
            pm = pm.scaled(160, 90, Qt::KeepAspectRatio, Qt::FastTransformation);
            for (int i = 0; i < list->count(); i++)
                if (list->item(i)->data(Qt::UserRole).toString() == id)
                    list->item(i)->setIcon(QIcon(pm));
        }
        return;
    }
    if (!pendingThumbs.contains(id)) {
        pendingThumbs.append(id);
        pumpThumbs();
    }
}

void YouTubeSearchDialog::pumpThumbs()
{
    static const int kMaxConcurrentThumbs = 2;
    while (activeThumbs < kMaxConcurrentThumbs && !pendingThumbs.isEmpty()) {
        const QString id = pendingThumbs.takeFirst();
        const QString file = thumbDir + "/" + id + ".jpg";
        activeThumbs++;

        QProcess *p = new QProcess(this);
        setLowPriorityProcess(p);
        connect(p, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                this, [this, p, id, file](int code, QProcess::ExitStatus) {
            p->deleteLater();
            activeThumbs--;
            if (code == 0 && QFile::exists(file)) {
                QPixmap pm(file);
                if (!pm.isNull()) {
                    pm = pm.scaled(160, 90, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                    for (int i = 0; i < list->count(); i++)
                        if (list->item(i)->data(Qt::UserRole).toString() == id)
                            list->item(i)->setIcon(QIcon(pm));
                }
            }
            pumpThumbs();
        });
        p->start("curl.exe", { "-s", "-L", "--fail", "-o", QDir::toNativeSeparators(file),
                               "https://i.ytimg.com/vi/" + id + "/mqdefault.jpg" });
    }
}

// ---- player ----------------------------------------------------------------

#ifdef PTHK_WEBENGINE
#include <QSettings>

static const char *kPlayerOrigin = "https://pthk-karaoke.local";

YouTubePlayer::YouTubePlayer(QWidget *parent) : QWebEngineView(parent)
{
    // Clean up any stale persistent ServiceWorker / CacheStorage data that crashes QtWebEngine 5.15
    const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (!appData.isEmpty()) {
        QDir(appData + "/QtWebEngine/Default/Service Worker").removeRecursively();
        QDir(appData + "/QtWebEngine/Default/Cache").removeRecursively();
    }

    // Use an off-the-record (in-memory) profile and disable CacheStorage/ServiceWorker APIs
    // to prevent Chromium 83 LegacyCacheStorageCache null-pointer crashes on YouTube embeds.
    QWebEngineProfile *prof = new QWebEngineProfile(this);
    prof->setHttpCacheType(QWebEngineProfile::MemoryHttpCache);
    prof->setPersistentCookiesPolicy(QWebEngineProfile::NoPersistentCookies);

    QWebEngineScript swDisableScript;
    swDisableScript.setName(QStringLiteral("DisableServiceWorkerAndCacheStorage"));
    swDisableScript.setInjectionPoint(QWebEngineScript::DocumentCreation);
    swDisableScript.setWorldId(QWebEngineScript::MainWorld);
    swDisableScript.setRunsOnSubFrames(true);
    swDisableScript.setSourceCode(QStringLiteral(
        "(function(){"
        "  var dummyCache = { open: function(){ return Promise.reject(); }, match: function(){ return Promise.reject(); }, has: function(){ return Promise.resolve(false); }, delete: function(){ return Promise.resolve(false); }, keys: function(){ return Promise.resolve([]); } };"
        "  try { Object.defineProperty(window, 'caches', { get: function(){ return dummyCache; }, configurable: true }); } catch(e) {}"
        "  try { Object.defineProperty(navigator, 'serviceWorker', { get: function(){ return undefined; }, configurable: true }); } catch(e) {}"
        "  try { if (navigator.storage && navigator.storage.estimate) {"
        "    navigator.storage.estimate = function(){ return Promise.resolve({usage:0, quota:0}); };"
        "  } } catch(e) {}"
        "})();"
    ));
    prof->scripts()->insert(swDisableScript);

    QWebEngineScript ccStyleScript;
    ccStyleScript.setName(QStringLiteral("YouTubeCaptionStyleHandler"));
    ccStyleScript.setInjectionPoint(QWebEngineScript::DocumentReady);
    ccStyleScript.setWorldId(QWebEngineScript::MainWorld);
    ccStyleScript.setRunsOnSubFrames(true);
    ccStyleScript.setSourceCode(QStringLiteral(
        "(function() {"
        "  var style = document.createElement('style');"
        "  style.id = 'pthk_caption_style';"
        "  style.textContent = '.ytp-caption-window-container, .ytp-caption-window-bottom, div[class*=\"ytp-caption-window\"] { display: none !important; }';"
        "  function apply() {"
        "    if (document.head && !document.getElementById('pthk_caption_style')) {"
        "      document.head.appendChild(style);"
        "    }"
        "  }"
        "  apply();"
        "  document.addEventListener('DOMContentLoaded', apply);"
        "  window.addEventListener('message', function(e) {"
        "    if (e.data && e.data.type === 'PTHK_TOGGLE_CAPTIONS') {"
        "      var el = document.getElementById('pthk_caption_style');"
        "      if (e.data.visible) {"
        "        if (el) el.remove();"
        "      } else {"
        "        if (!el && document.head) document.head.appendChild(style);"
        "      }"
        "    }"
        "  });"
        "})();"
    ));
    prof->scripts()->insert(ccStyleScript);

    QWebEnginePage *customPage = new QWebEnginePage(prof, this);
    setPage(customPage);

    page()->settings()->setAttribute(QWebEngineSettings::PlaybackRequiresUserGesture, false);
    page()->setBackgroundColor(Qt::black);
    setContextMenuPolicy(Qt::NoContextMenu);
    setFocusPolicy(Qt::NoFocus);
    setAttribute(Qt::WA_TransparentForMouseEvents);   // clicks / right-click go to the karaoke screen
    pollTimer.setInterval(250);
    connect(&pollTimer, &QTimer::timeout, this, &YouTubePlayer::poll);
}

void YouTubePlayer::playVideo(const QString &videoId, int volume)
{
    static const QRegularExpression validId("^[A-Za-z0-9_-]{11}$");
    if (!validId.match(videoId).hasMatch()) {
        emit failed(tr("รหัสคลิปไม่ถูกต้อง"), false);
        return;
    }
    active = true;
    started = false;
    currentId = videoId;
    paused = false;
    duration = 0;
    waitedMs = 0;
    lastPos = -1;
    stuckMs = 0;

    const int clampedVol = qBound(0, volume, 100);
    const QString vq = PerfMode::onlineQuality(QSettings().value("YtVideoQuality", "hd720").toString());   // low-spec mode: smaller
    const bool showCc = QSettings().value("YtShowSubtitles", false).toBool();
    subtitlesVisible = showCc;

    // If IFrame is already loaded and ready, tell JS to switch video directly via loadVideoById!
    if (pageReady) {
        const QString js = QString(
            "if (window.pthkPlayerReady && window.P && typeof window.P.loadVideoById === 'function') {"
            "  E = 0; P.setVolume(%1);"
            "  P.loadVideoById({videoId: '%2', suggestedQuality: '%3'});"
            "  var ifr = document.querySelector('iframe');"
            "  if (ifr && ifr.contentWindow) {"
            "    ifr.contentWindow.postMessage({type: 'PTHK_TOGGLE_CAPTIONS', visible: %4}, '*');"
            "  }"
            "  if (%4) { try { P.loadModule('captions'); } catch(e){} }"
            "  else { try { P.unloadModule('captions'); P.unloadModule('cc'); } catch(e){} }"
            "} else {"
            "  window.pendingVideo = {id: '%2', vol: %1, q: '%3'};"
            "}"
        ).arg(clampedVol).arg(videoId).arg(vq).arg(showCc ? "true" : "false");
        page()->runJavaScript(js);
        pollTimer.start();
        return;
    }

    const QString html = QString(
        "<!DOCTYPE html><html><head><meta charset='utf-8'><style>"
        "html,body{margin:0;height:100%;background:#000;overflow:hidden}#p{width:100%;height:100%}"
        "</style></head><body><div id='p'></div><script>"
        "var P=null,E=0,VQ='%4',pthkPlayerReady=false,pendingVideo=null,showCc=%5;"
        "function onYouTubeIframeAPIReady(){P=new YT.Player('p',{"
        "width:'100%',height:'100%',videoId:'%1',"
        "playerVars:{autoplay:1,controls:0,rel:0,modestbranding:1,iv_load_policy:3,playsinline:1,fs:0,disablekb:1,cc_load_policy:%6,origin:'%3'},"
        "events:{"
        "onReady:function(e){"
        "  pthkPlayerReady=true;"
        "  if(pendingVideo){"
        "    e.target.setVolume(pendingVideo.vol);"
        "    if(pendingVideo.q&&e.target.setPlaybackQuality)e.target.setPlaybackQuality(pendingVideo.q);"
        "    e.target.loadVideoById({videoId:pendingVideo.id,suggestedQuality:pendingVideo.q});"
        "    pendingVideo=null;"
        "  }else{"
        "    e.target.setVolume(%2);"
        "    if(VQ&&e.target.setPlaybackQuality)e.target.setPlaybackQuality(VQ);"
        "    e.target.playVideo();"
        "  }"
        "  if(!showCc){"
        "    try{e.target.unloadModule('captions');e.target.unloadModule('cc');}catch(x){}"
        "    try{e.target.setOption('captions','track',{});}catch(x){}"
        "  }else{"
        "    try{e.target.loadModule('captions');}catch(x){}"
        "  }"
        "  var ifr=document.querySelector('iframe');"
        "  if(ifr&&ifr.contentWindow){"
        "    ifr.contentWindow.postMessage({type:'PTHK_TOGGLE_CAPTIONS',visible:showCc},'*');"
        "  }"
        "},"
        "onStateChange:function(e){},"
        "onError:function(e){E=e.data;}"
        "}});}"
        "function pthkState(){if(!P||!P.getPlayerState)return JSON.stringify({s:-2,e:E});"
        "var v='';try{v=P.getVideoData().video_id||'';}catch(x){}"
        "return JSON.stringify({s:P.getPlayerState(),t:P.getCurrentTime(),d:P.getDuration(),e:E,v:v});}"
        "</script><script src='https://www.youtube.com/iframe_api'></script></body></html>")
        .arg(videoId).arg(clampedVol).arg(kPlayerOrigin).arg(vq).arg(showCc ? "true" : "false").arg(showCc ? "1" : "0");
    setHtml(html, QUrl(QString(kPlayerOrigin) + "/"));
    pageReady = true;
    playerUp = false;
    pollTimer.start();
}

void YouTubePlayer::poll()
{
    page()->runJavaScript("typeof pthkState=='function'?pthkState():''", [this](const QVariant &v) {
        const QJsonObject o = QJsonDocument::fromJson(v.toString().toUtf8()).object();
        if (!o.isEmpty() && o.value("s").toInt() != -2)
            playerUp = true;
        if (!active)
            return;
        const int err = o.value("e").toInt();
        if (err != 0) {
            active = false;
            pollTimer.stop();
            QString msg;
            bool canDownload = false;
            switch (err) {
            case 2:   msg = tr("รหัสคลิปไม่ถูกต้อง"); break;
            case 5:   msg = tr("ตัวเล่น YouTube เล่นคลิปนี้ไม่ได้"); canDownload = true; break;
            case 100: msg = tr("ไม่พบคลิปนี้ (ถูกลบ หรือเป็นคลิปส่วนตัว)"); break;
            default:  msg = tr("เจ้าของคลิปไม่อนุญาตให้เล่นนอกเว็บ YouTube"); canDownload = true; break;
            }
            emit failed(msg, canDownload);
            return;
        }
        const int state = o.isEmpty() ? -2 : o.value("s").toInt();
        // The player is reused for the next clip (loadVideoById): for a moment it still reports the
        // previous clip (playing, its time, even "ended"). Those reports are ignored, and the clip
        // counts as started only once it really plays. Before, "buffering" / the old clip's state
        // started it at once: the sound gate opened and the previous song's sound came in first.
        const QString vid = o.value("v").toString();
        const bool otherClip = !vid.isEmpty() && vid != currentId;
        const double tNow = o.value("t").toDouble();
        if (!otherClip && (state == 1 || ((state == 2 || state == 3) && tNow >= 0.3)))
            started = true;
        if (otherClip && !started) {
            waitedMs += pollTimer.interval();
            if (waitedMs > 25000) {
                active = false;
                pollTimer.stop();
                emit failed(tr("โหลดคลิปจาก YouTube ไม่ได้ ตรวจสอบอินเทอร์เน็ต"), false);
            }
            return;
        }
        if (!started) {
            waitedMs += pollTimer.interval();
            if (waitedMs > 25000) {
                active = false;
                pollTimer.stop();
                emit failed(tr("โหลดคลิปจาก YouTube ไม่ได้ ตรวจสอบอินเทอร์เน็ต"), false);
            }
            return;
        }
        const qint64 d = qint64(o.value("d").toDouble() * 1000);
        if (d > 0 && d != duration) {
            duration = d;
            emit durationChanged(d);
        }
        const qint64 t = qint64(o.value("t").toDouble() * 1000);
        emit positionChanged(t);

        // After a jump to (or near) the very end, YouTube's player often stops on the last
        // frame (paused / buffering) without ever reporting "ended". Not paused by us, near the
        // end and not moving for 1.5 s = the clip is over.
        const bool nearEnd = duration > 0 && t >= duration - 1500;
        if (state != 0 && nearEnd && !paused && qAbs(t - lastPos) < 50)
            stuckMs += pollTimer.interval();
        else
            stuckMs = 0;
        lastPos = t;

        if (state == 0 || stuckMs >= 1500) {    // ended
            active = false;
            pollTimer.stop();
            emit ended();
        }
    });
}

void YouTubePlayer::pause()
{
    paused = true;
    page()->runJavaScript("P&&P.pauseVideo&&P.pauseVideo()");
}

void YouTubePlayer::resume()
{
    paused = false;
    page()->runJavaScript("P&&P.playVideo&&P.playVideo()");
}

void YouTubePlayer::seek(qint64 ms, bool allowSeekAhead)
{
    page()->runJavaScript(QString("P&&P.seekTo&&P.seekTo(%1,%2)").arg(ms / 1000.0).arg(allowSeekAhead ? "true" : "false"));
}

void YouTubePlayer::setVolume(int volume)
{
    page()->runJavaScript(QString("P&&P.setVolume&&P.setVolume(%1)").arg(qBound(0, volume, 100)));
}

void YouTubePlayer::setSubtitlesVisible(bool visible)
{
    subtitlesVisible = visible;
    const QString js = QString(
        "var ifr = document.querySelector('iframe');"
        "if (ifr && ifr.contentWindow) {"
        "  ifr.contentWindow.postMessage({type: 'PTHK_TOGGLE_CAPTIONS', visible: %1}, '*');"
        "}"
        "if (window.P) {"
        "  if (%1) {"
        "    try { P.loadModule('captions'); } catch(e){}"
        "  } else {"
        "    try { P.unloadModule('captions'); P.unloadModule('cc'); } catch(e){}"
        "    try { P.setOption('captions', 'track', {}); } catch(e){}"
        "  }"
        "}"
    ).arg(visible ? "true" : "false");
    page()->runJavaScript(js);
}


void YouTubePlayer::stopVideo()
{
    active = false;
    paused = false;
    started = false;
    pollTimer.stop();
    if (pageReady && !playerUp) {
        // Still loading: "stop" would find no player yet, and once loaded the clip played by itself
        // (autoplay) - at its full level, unseen by the program: idle music went on under the next
        // song and the stop button could not stop it (2026-12-12).
        silence();
        return;
    }
    if (pageReady) {
        page()->runJavaScript("if (window.P && typeof window.P.stopVideo === 'function') P.stopVideo();");
    }
}

void YouTubePlayer::silence()
{
    active = false;
    paused = false;
    started = false;
    pollTimer.stop();
    setHtml(QStringLiteral("<html><body style='background:#000'></body></html>"));
    pageReady = false;
    playerUp = false;
}
#endif

