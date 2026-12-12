#ifndef YOUTUBE_H
#define YOUTUBE_H

// YouTube support:
//  - YouTubeDownloadDialog: downloads a clip from a link with yt-dlp (+ ffmpeg) into the
//    VIDEO folder, so it plays like any other video song.
//  - YouTubeBrowser: plays YouTube online in an embedded browser (needs Qt WebEngine).
// yt-dlp / ffmpeg are not shipped; they are fetched from their official GitHub releases
// on first use (after asking) into %LOCALAPPDATA%\PTHK Karaoke\tools.

#include <QDialog>
#include <QProcess>
#include <QPointer>
#include <QVector>
#include <QStringList>
#include <QProcess>
#include <functional>

class QLineEdit;
class QCheckBox;
class QProgressBar;
class QLabel;
class QPushButton;
class QNetworkAccessManager;
class QFile;

namespace YtTools {
QString toolsDir();
QString ytdlpPath();        // empty when not found
QString ffmpegPath();       // empty when not found
bool isYouTubeUrl(const QString &url);
// yt-dlp arguments for a video file Windows plays (H.264 + AAC in .mp4) with YouTube's best sound:
// the Opus track (full range to 20 kHz) made into AAC 256k. YouTube's own AAC (128k) cuts everything
// above 16 kHz, which makes cymbals and voices dull. Falls back to the AAC track when there is no Opus.
QStringList formatArgs(int maxHeight);
// After yt-dlp (formatArgs merges into .mkv in a second, Opus sound kept): the sound to AAC 256k in an
// .mp4 Windows plays, by our own ffmpeg so the progress is known (0..100 to onProgress; the merge
// inside yt-dlp gave none: the cut button sat at 99 % for up to a minute on a long clip). An .mp4
// in already is returned as it is. onDone gets the .mp4 ("" when it failed); the .mkv is removed.
// The process is returned (kill it to cancel), nullptr when nothing had to be done.
QProcess *convertForWindows(QObject *ctx, const QString &in, const std::function<void(int)> &onProgress,
                            const std::function<void(const QString &)> &onDone);
// the .mp4 convertForWindows makes from in
QString convertedName(const QString &in);
}

class YouTubeDownloadDialog : public QDialog
{
    Q_OBJECT
public:
    YouTubeDownloadDialog(const QString &outDir, const QString &url, QWidget *parent = nullptr);
    ~YouTubeDownloadDialog() override;

signals:
    void downloaded(const QString &file, bool enqueue);

protected:
    void reject() override;

private:
    void start();
    void fetchTools();
    void fetchNext();
    void runYtdlp();
    void setBusy(bool busy);

    QString outDir;
    QLineEdit *edUrl;
    QCheckBox *chkQueue;
    QProgressBar *progress;
    QLabel *lbStatus;
    QPushButton *btnStart;

    QNetworkAccessManager *net = nullptr;
    QFile *dlFile = nullptr;
    QStringList pendingTools;
    QPointer<QProcess> proc;
    QString printFile;
    int part = 0;
    int lastPct = 0;
};

// One search result / queue entry from YouTube
struct YtItem {
    QString id;         // video id
    QString title;
    QString channel;
    int seconds = 0;
};

// YouTube songs sung on this computer (youtube-history.json next to the tools folder)
namespace YtHistory {
struct Entry {
    YtItem item;
    int count = 0;
    qint64 last = 0;        // msecs since epoch
};
void record(const YtItem &item);                // one more time sung
void setDuration(const QString &id, int seconds);
QVector<Entry> all();
QStringList genres();                           // the genre buttons of the home page
void setGenres(const QStringList &list);
}

class QListWidget;
class QListWidgetItem;
class QGridLayout;
class QLayout;

// Search YouTube by song name (yt-dlp "ytsearch", no API key) and pick songs from a list.
// Opens on a home page: songs sung lately / most, YouTube's "Mix" after the current (or last)
// song, genre buttons and a random pick.
class YouTubeSearchDialog : public QDialog
{
    Q_OBJECT
public:
    // seed: the YouTube song the "next songs" follow (the playing one); empty = the last sung
    explicit YouTubeSearchDialog(QWidget *parent = nullptr, const YtItem &seed = YtItem());
    ~YouTubeSearchDialog() override;

    // Folder of the downloaded clips: the "ดาวน์โหลด" button lists these files (played
    // locally, with the AI vocal cut). Their items carry id "file:<absolute path>".
    void setLocalVideoDir(const QString &dir) { localDir = dir; }

signals:
    void playNow(const YtItem &item);
    void addToQueue(const YtItem &item);
    void downloadRequested(const QString &url);

protected:
    void keyPressEvent(QKeyEvent *e) override;

private:
    void search();
    void showHome();
    void showLocalVideos();
    void loadSuggestions();
    void pickRandom();
    void buildGenreButtons();
    void editGenres();
    bool ensureYtdlp();
    YtItem currentItem() const;
    void addHeader(const QString &text);
    QListWidgetItem *addSong(const YtItem &it, const QString &extra = QString());
    void loadThumb(const QString &id);
    void pumpThumbs();
    QString localThumbFile(const QString &video) const;   // cached picture of a clip on disk
    void pumpLocalThumbs();                               // made from the clip itself (ffmpeg)
    QProcess *startYtdlp(const QStringList &args);

    QLineEdit *edSearch;
    QCheckBox *chkKaraoke;
    QListWidget *list;
    QLabel *lbStatus;
    QWidget *genreBox;
    QLayout *genreGrid;               // genre chips (flow layout)
    QPointer<QProcess> proc;            // search
    QPointer<QProcess> mixProc;         // suggestions
    QString thumbDir;
    YtItem seed;
    QVector<YtItem> suggestions;        // the "next songs" of the home page
    bool homeMode = false;
    QString localDir;
    QStringList pendingThumbs;
    QStringList pendingLocalThumbs;             // clips on disk still without a picture
    int activeThumbs = 0;
};

#ifdef PTHK_WEBENGINE
#include <QWebEngineView>
#include <QTimer>

// Plays one YouTube clip with YouTube's own embedded player, filling the karaoke screen.
// Interface like the media player: position / duration in ms, ended, failed.
class YouTubePlayer : public QWebEngineView
{
    Q_OBJECT
public:
    explicit YouTubePlayer(QWidget *parent);

    void playVideo(const QString &videoId, int volume);
    void pause();
    void resume();
    void stopVideo();
    // stops it for certain, also a clip still loading: the page is emptied (next play loads it again)
    void silence();
    void seek(qint64 ms, bool allowSeekAhead = true);
    void setVolume(int volume);
    void setSubtitlesVisible(bool visible);
    bool isSubtitlesVisible() const { return subtitlesVisible; }
    bool isPaused() const { return paused; }
    // the clip of the last playVideo() has started (until then the view may still show the previous one)
    bool isStarted() const { return active && started; }
    qint64 durationMs() const { return duration; }

signals:
    void durationChanged(qint64 ms);
    void positionChanged(qint64 ms);
    void ended();
    void failed(const QString &message, bool canDownload);

private:
    void poll();

    QTimer pollTimer;
    bool paused = false;
    bool active = false;
    bool started = false;
    QString currentId;          // the clip asked for: what the player reports about another one is ignored
    qint64 duration = 0;
    int waitedMs = 0;
    qint64 lastPos = -1;        // stuck-at-the-end detection (see poll)
    int stuckMs = 0;
    bool pageReady = false;
    bool playerUp = false;      // YouTube's player in the page answers (its API loaded): stopVideo() works
    bool subtitlesVisible = false;
};
#endif

#endif // YOUTUBE_H
