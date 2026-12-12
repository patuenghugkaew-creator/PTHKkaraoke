// AI vocal separation of songs on disk (downloaded YouTube clips, video and MP3 songs), made window
// by window (~5.8 s each) and kept next to the file:
//     <file>.ai.wav        complete: 4-channel WAV, ch 1-2 = music L/R, ch 3-4 = vocals L/R, 44.1 kHz 16-bit
//     <file>.ai.part.wav   while being made: the same layout, windows not made yet are silent
//     <file>.ai.part.map   which windows are made, and the cross-fade tail of each
// While a song plays with the vocal cut on, the windows from the play position on are made first.
// On most PCs that is faster than the song plays, so the clean AI sound starts a few seconds after
// pressing play (or jumping); until then the fast cut is heard (StemMixer). Closing the program keeps
// the windows already made; the work goes on from there next time.
#ifndef AISTEMS_H
#define AISTEMS_H

#include "AiVocal.h"
#include "VocalRemover.h"

#include <bass.h>
#include <bassmix.h>

#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QStringList>

#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

// ---- a file opened for reading / writing at offsets, shareable while the other side has it open ----
class StemFile
{
public:
    ~StemFile() { close(); }
    bool open(const QString &path, bool write, bool create)
    {
        close();
        h = CreateFileW(reinterpret_cast<const wchar_t *>(path.utf16()),
                        write ? (GENERIC_READ | GENERIC_WRITE) : GENERIC_READ,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        create ? CREATE_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        return h != INVALID_HANDLE_VALUE;
    }
    bool isOpen() const { return h != INVALID_HANDLE_VALUE; }
    void close()
    {
        if (h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
        h = INVALID_HANDLE_VALUE;
    }
    long long size() const
    {
        LARGE_INTEGER s;
        return (isOpen() && GetFileSizeEx(h, &s)) ? s.QuadPart : -1;
    }
    bool resize(long long bytes)
    {
        LARGE_INTEGER p;
        p.QuadPart = bytes;
        return SetFilePointerEx(h, p, nullptr, FILE_BEGIN) && SetEndOfFile(h);
    }
    bool readAt(long long off, void *buf, DWORD n) const
    {
        OVERLAPPED o = {};
        o.Offset = DWORD(off & 0xFFFFFFFF);
        o.OffsetHigh = DWORD(off >> 32);
        DWORD got = 0;
        return ReadFile(h, buf, n, &got, &o) && got == n;
    }
    bool writeAt(long long off, const void *buf, DWORD n)
    {
        OVERLAPPED o = {};
        o.Offset = DWORD(off & 0xFFFFFFFF);
        o.OffsetHigh = DWORD(off >> 32);
        DWORD put = 0;
        return WriteFile(h, buf, n, &put, &o) && put == n;
    }

private:
    HANDLE h = INVALID_HANDLE_VALUE;
};

// ---- what the player needs to know about one song's stems (shared with the maker thread) --------
struct StemTrack
{
    static const int STEP = AiWindowSeparator::STEP;
    static const int WAV_HEADER = 44;
    static const int FRAME_BYTES = 8;           // 4 channels x 16 bit

    QString file;                               // the song
    std::atomic<bool> ready{false};             // frames / nWin / done are set (made by the maker)
    std::atomic<bool> complete{false};          // <file>.ai.wav is there
    long long frames = 0;                       // 44.1 kHz frames
    int nWin = 0;
    std::unique_ptr<std::atomic<unsigned char>[]> done;
    std::atomic<int> doneCount{0};

    // the AI sound of this 44.1 kHz frame can be read
    bool frameReady(long long f) const
    {
        if (complete.load(std::memory_order_acquire))
            return true;
        if (!ready.load(std::memory_order_acquire))
            return false;
        if (f < 0)
            f = 0;
        long long k = f / STEP;
        if (k >= nWin)
            k = nWin - 1;
        return k >= 0 && done[size_t(k)].load(std::memory_order_acquire) != 0;
    }
};

// ---- the maker: one background thread, the playing song first ------------------------------------
class AiStemMaker
{
public:
    static QString stemPath(const QString &f) { return f + ".ai.wav"; }
    static QString partPath(const QString &f) { return f + ".ai.part.wav"; }
    static QString mapPath(const QString &f) { return f + ".ai.part.map"; }
    // complete stems, made after the song file
    static bool hasStems(const QString &f)
    {
        const QFileInfo s(stemPath(f)), v(f);
        return s.exists() && s.size() > 1024 && s.lastModified() >= v.lastModified();
    }
    static bool hasPart(const QString &f) { return QFile::exists(mapPath(f)) && QFile::exists(partPath(f)); }

    // called from the maker thread
    std::function<void(const QString &line)> onLog;          // diagnostics
    std::function<void(const QString &file, int percent)> onProgress;
    std::function<void(const QString &file, bool ok, const QString &error)> onDone;
    // the graphics card stopped answering twice: the AI goes on with the CPU (maker thread)
    std::function<void(const QString &error)> onGpuLost;

    AiStemMaker()
    {
        worker = std::thread([this]() { run(); });
    }
    ~AiStemMaker() { shutdown(); }

    void shutdown()
    {
        quit.store(true);
        cv.notify_all();
        if (worker.joinable())
            worker.join();
    }

    // model for new work (a half-made song keeps the model it was started with)
    void configure(const QString &modelsDir, const QString &modelKey, bool gpu)
    {
        std::lock_guard<std::mutex> lock(m);
        cfgModels = modelsDir;
        cfgKey = modelKey;
        cfgGpu = gpu;
    }

    // The stems of a song, for the player: complete, half-made or not started (filled in later).
    std::shared_ptr<StemTrack> track(const QString &file)
    {
        std::lock_guard<std::mutex> lock(m);
        return jobFor(file)->t;
    }

    // The song plays with the vocal cut on, at `sec`: make its windows from there first.
    void setFocus(const QString &file, double sec)
    {
        {
            std::lock_guard<std::mutex> lock(m);
            std::shared_ptr<Job> j = jobFor(file);
            if (j->failed)
                return;
            focusFrame.store((long long)((std::max)(0.0, sec) * AiVocalEngine::SR));
            if (focus == j)
                return;
            focus = j;
            yielding.store(false);
        }
        cv.notify_all();
    }
    void clearFocus()
    {
        std::lock_guard<std::mutex> lock(m);
        focus.reset();
        yielding.store(false);
    }
    // made in the background (one after another) while no video / YouTube song plays
    void enqueue(const QString &file)
    {
        {
            std::lock_guard<std::mutex> lock(m);
            std::shared_ptr<Job> j = jobFor(file);
            if (j->t->complete.load() || j->failed || background.contains(j))
                return;
            background.append(j);
        }
        cv.notify_all();
    }
    // The video picture fell behind while the AI worked: the window being made is dropped and no
    // more are made while this song plays (they are made later, when no video plays).
    void yieldToVideo()
    {
        if (yielding.exchange(true))
            return;
        std::lock_guard<std::mutex> lock(liveMx);
        if (live)
            live->cancel();
        if (onLog)
            onLog("AI maker: steps aside for the rest of this song (the picture fell behind)");
    }
    bool yieldingToVideo() const { return yielding.load(); }

    // Low-spec mode: at most this many CPU threads for the model (0 = the usual 2..4)
    void setMaxThreads(int n) { maxThreads.store(n); }
    // Seconds to make one window (~5.76 s of song) with the model in use, measured here (-1: not
    // yet), and which one it is ("light_cpu", "hq_gpu", ...).
    double measuredWindowSec(QString *what = nullptr) const
    {
        std::lock_guard<std::mutex> lock(measMx);
        if (what)
            *what = measWhat;
        return measSec.load();
    }

    // The song file is about to be deleted: stop work on it and close its stems files. A window being
    // made is cancelled; waits up to 6 s for the maker to let go. False if it still holds the song.
    bool forget(const QString &file)
    {
        const QString id = QFileInfo(file).absoluteFilePath().toLower();
        std::shared_ptr<Job> j;
        {
            std::lock_guard<std::mutex> lock(m);
            j = jobs.take(id);
            if (!j)
                return true;
            j->dropped.store(true);
            background.removeAll(j);
            if (focus == j)
                focus.reset();
            if (working == j) {
                std::lock_guard<std::mutex> l(liveMx);
                if (live)
                    live->cancel();
            }
        }
        cv.notify_all();
        for (int i = 0; i < 120; ++i) {
            {
                std::lock_guard<std::mutex> lock(m);
                if (working != j) {             // the maker does not touch it any more
                    release(*j);
                    j->wav.close();
                    j->map.close();
                    return true;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        return false;
    }

    // A video / YouTube picture plays: on the graphics card the maker rests between windows (as long
    // as a window took), so the card also draws the picture - unless the playing song itself needs the
    // windows soon (less than 30 s ahead of where it is). Measured: at full speed the picture lost ~20 %
    // of its frames while the AI worked.
    void setPaced(bool on)
    {
        paced.store(on);
        cv.notify_all();
    }
    // the songs coming next (the queue): prepared first, in this order
    void prioritize(const QStringList &files)
    {
        {
            std::lock_guard<std::mutex> lock(m);
            for (int i = files.size() - 1; i >= 0; --i) {
                std::shared_ptr<Job> j = jobFor(files[i]);
                if (j->t->complete.load() || j->failed)
                    continue;
                background.removeAll(j);
                background.prepend(j);
            }
        }
        cv.notify_all();
    }

    void setBackgroundAllowed(bool on)
    {
        backgroundOn.store(on);
        if (on)
            cv.notify_all();
    }
    QString currentFile() const
    {
        std::lock_guard<std::mutex> lock(m);
        return working ? working->t->file : QString();
    }

private:
    static const int CHUNK = AiWindowSeparator::CHUNK;
    static const int TRIM = AiWindowSeparator::TRIM;
    static const int XF = AiWindowSeparator::XF;
    static const int STEP = AiWindowSeparator::STEP;
    static const int MAP_HEADER = 64;

    struct Job
    {
        std::shared_ptr<StemTrack> t = std::make_shared<StemTrack>();
        bool failed = false;
        bool opened = false;
        std::atomic<bool> dropped{false};       // forget(): the song is being deleted
        QString key;                            // model of this song's windows
        // maker thread only:
        StemFile wav, map;
        std::vector<float> tails;               // nWin x 2 x XF (next window's cross-fade)
        std::vector<qint16> mix;                // decoded song, 44.1 kHz stereo
        long long decoded = 0;
        HSTREAM src = 0, mx = 0;
        int lastPct = -1;
    };

    // under m
    std::shared_ptr<Job> jobFor(const QString &file)
    {
        const QString id = QFileInfo(file).absoluteFilePath().toLower();
        std::shared_ptr<Job> &j = jobs[id];
        if (j && j->t->complete.load() && j != working && !QFile::exists(stemPath(file)))
            j.reset();                          // the stems file was deleted: start again
        if (!j) {
            j = std::make_shared<Job>();
            j->t->file = QFileInfo(file).absoluteFilePath();
            if (hasStems(file)) {
                const long long bytes = QFileInfo(stemPath(file)).size() - StemTrack::WAV_HEADER;
                j->t->frames = (std::max)(0LL, bytes / StemTrack::FRAME_BYTES);
                j->t->complete.store(true);
                j->t->ready.store(true);
            }
        }
        return j;
    }

    // ---- maker thread ----
    void run()
    {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        std::unique_ptr<AiWindowSeparator> sep;
        QString sepKey, sepModels;
        bool sepGpu = false;
        // The graphics card can stop answering (DirectML 887A0006 "device hung", seen 2026-11-14
        // on the first window of a song): the window is tried again with a new session, and after
        // a second time the CPU makes the rest of this run - the song is not lost.
        int gpuFails = 0;
        bool gpuLost = false;
        std::vector<float> win(size_t(2) * CHUNK), out(size_t(2) * CHUNK);
        // No video playing: 3/4 of the cores. A video playing: a quarter, so its picture keeps
        // its pace (with more, decoding the picture shared the cores with the AI and fell behind).
        const int cores = (std::max)(2, int(std::thread::hardware_concurrency()));
        int sepThreads = 0;

        while (!quit.load()) {
            std::shared_ptr<Job> job;
            long long want = -1;
            QString models, newKey;
            bool gpu = false;
            {
                std::unique_lock<std::mutex> lock(m);
                if (focus && !focus->failed && !focus->t->complete.load()) {
                    job = focus;
                    want = focusFrame.load();
                } else if (backgroundOn.load()) {
                    for (int i = 0; i < background.size(); ++i) {
                        if (background[i]->failed || background[i]->t->complete.load()) {
                            background.removeAt(i--);
                            continue;
                        }
                        job = background[i];
                        break;
                    }
                }
                if (!job) {
                    if (working)
                        release(*working);      // free the decoded song while idle
                    working.reset();
                    cv.wait_for(lock, std::chrono::milliseconds(500));
                    continue;
                }
                if (working != job) {
                    QElapsedTimer t;
                    t.start();
                    if (working)
                        release(*working);
                    working = job;
                    if (onLog)
                        onLog(QString("AI maker: now %1 (freed the previous song in %2 ms, under lock)")
                              .arg(QFileInfo(job->t->file).fileName()).arg(t.elapsed()));
                }
                models = cfgModels;
                newKey = cfgKey;
                gpu = cfgGpu && !gpuLost && !AiVocalEngine::gpuBroken();
            }

            if (yielding.load() && !backgroundOn.load()) {   // the video needs the CPU
                std::unique_lock<std::mutex> lock(m);
                cv.wait_for(lock, std::chrono::milliseconds(300));
                continue;
            }
            if (job->dropped.load()) {
                drop(job);
                continue;
            }
            // 4 threads: measured on a 16-thread PC (2026-11-14, hq model, one window): 2 = 5.8 s,
            // 4 = 4.0 s, 8 = 4.0 s, 12 = 3.7 s - and with the program running, 12 threads were slower
            // (5.7 s) and made the whole PC sluggish. One count also means no model reload each time
            // a video starts / stops (the count used to change with it).
            int threads = (std::max)(2, (std::min)(4, cores / 2));
            if (maxThreads.load() > 0)
                threads = (std::min)(threads, maxThreads.load());
            QString err;
            QElapsedTimer openClock;
            openClock.start();
            const bool wasOpened = job->opened;
            if (!job->opened && !openJob(*job, newKey, err)) {
                fail(job, err);
                continue;
            }
            if (!wasOpened && onLog)
                onLog(QString("AI maker: opened %1 in %2 ms (%3 windows, %4 made)")
                      .arg(QFileInfo(job->t->file).fileName()).arg(openClock.elapsed())
                      .arg(job->t->nWin).arg(job->t->doneCount.load()));
            if (!sep || sepKey != job->key || sepGpu != gpu || sepModels != models || (!gpu && sepThreads != threads)) {
                sep.reset();
                sep.reset(new AiWindowSeparator(models, job->key, gpu, threads));
                sepThreads = threads;
                if (onLog)
                    onLog(QString("AI maker: model %1 on %2, %3 threads").arg(job->key).arg(gpu ? "GPU" : "CPU").arg(threads));
                {
                    std::lock_guard<std::mutex> lock(measMx);
                    const QString what = job->key + (gpu ? "_gpu" : "_cpu");
                    if (what != measWhat)
                        measSec.store(-1.0);
                    measWhat = what;
                }
                sepKey = job->key;
                sepGpu = gpu;
                sepModels = models;
                if (!sep->ok()) {
                    err = sep->error();
                    sep.reset();
                    if (gpu) {                  // no session on the graphics card: the CPU
                        gpuLost = true;
                        if (onLog)
                            onLog("AI maker: no GPU session, the CPU goes on: " + err.left(200));
                        if (onGpuLost)
                            onGpuLost(err);
                        continue;
                    }
                    fail(job, err);
                    continue;
                }
            }
            if (job->dropped.load()) {
                drop(job);
                continue;
            }
            if (want >= 0)
                want = focusFrame.load();       // where the song is now (opening / loading took time)
            const int k = pickWindow(*job, want);
            if (k < 0) {
                finish(job);
                continue;
            }
            QElapsedTimer winClock;
            winClock.start();
            const long long decodedBefore = job->decoded;
            const bool made = makeWindow(*job, k, *sep, win, out, err);
            if (job->dropped.load()) {
                drop(job);
                continue;
            }
            if (!made) {
                if (yielding.load() || quit.load())
                    continue;                   // stopped for the picture: not an error
                if (sepFailed && sepGpu) {
                    // the graphics card: a new session (the driver resets it in ~2 s), then the CPU
                    sep.reset();
                    ++gpuFails;
                    if (gpuFails >= 2) {
                        gpuLost = true;
                        AiVocalEngine::setGpuBroken();      // the live cut too
                    }
                    if (onLog)
                        onLog(QString("AI maker: the graphics card stopped (%1 time(s)), %2: %3")
                              .arg(gpuFails).arg(gpuLost ? "the CPU goes on" : "new session")
                              .arg(err.left(200)));
                    if (gpuLost && onGpuLost)
                        onGpuLost(err);
                    std::unique_lock<std::mutex> lock(m);
                    cv.wait_for(lock, std::chrono::milliseconds(2500));
                    continue;
                }
                fail(job, err);
                continue;
            }
            if (onLog)
                onLog(QString("AI maker: window %1 in %2 ms (decoded %3 s first)")
                      .arg(k).arg(winClock.elapsed()).arg((job->decoded - decodedBefore) / double(AiVocalEngine::SR), 0, 'f', 1));
            const int pct = int(job->t->doneCount.load() * 100LL / (std::max)(1, job->t->nWin));
            if (pct != job->lastPct) {
                job->lastPct = pct;
                if (onProgress)
                    onProgress(job->t->file, pct);
            }
            if (job->t->doneCount.load() >= job->t->nWin) {
                finish(job);
                continue;
            }
            if (paced.load() && sepGpu) {
                const bool playingNeedsIt = want >= 0
                        && (long long)(k + 1) * STEP < want + 30LL * AiVocalEngine::SR;
                if (!playingNeedsIt) {
                    std::unique_lock<std::mutex> lock(m);
                    cv.wait_for(lock, std::chrono::milliseconds((std::max)(qint64(300), winClock.elapsed())));
                }
            }
        }
        std::lock_guard<std::mutex> lock(m);
        if (working)
            release(*working);
    }

    // forget() was called for the song being worked on: let it go
    void drop(const std::shared_ptr<Job> &job)
    {
        release(*job);
        job->wav.close();
        job->map.close();
        std::lock_guard<std::mutex> lock(m);
        if (working == job)
            working.reset();
        if (onLog)
            onLog(QString("AI maker: dropped %1 (deleted)").arg(QFileInfo(job->t->file).fileName()));
    }

    void fail(const std::shared_ptr<Job> &job, const QString &err)
    {
        {
            std::lock_guard<std::mutex> lock(m);
            job->failed = true;
            if (focus == job)
                focus.reset();
        }
        release(*job);
        job->wav.close();
        job->map.close();
        if (onDone)
            onDone(job->t->file, false, err);
    }

    // decoded sound and decoder of a song not being worked on
    static void release(Job &j)
    {
        if (j.mx)
            BASS_StreamFree(j.mx);          // frees the source too (AUTOFREE)
        j.mx = j.src = 0;
        std::vector<qint16>().swap(j.mix);
        j.decoded = 0;
    }

    bool startDecoder(Job &j, QString &err)
    {
        const QString f = j.t->file;
        j.src = BASS_StreamCreateFile(FALSE, f.utf16(), 0, 0, BASS_STREAM_DECODE | BASS_SAMPLE_FLOAT | BASS_UNICODE);
        if (!j.src) {
            err = QString::fromUtf8("อ่านเสียงของไฟล์ไม่ได้ (BASS error %1)").arg(BASS_ErrorGetCode());
            return false;
        }
        j.mx = BASS_Mixer_StreamCreate(AiVocalEngine::SR, 2, BASS_STREAM_DECODE | BASS_SAMPLE_FLOAT | BASS_MIXER_END);
        if (!j.mx || !BASS_Mixer_StreamAddChannel(j.mx, j.src, BASS_MIXER_CHAN_NORAMPIN | BASS_STREAM_AUTOFREE)) {
            BASS_StreamFree(j.src);
            if (j.mx)
                BASS_StreamFree(j.mx);
            j.src = j.mx = 0;
            err = QString::fromUtf8("แปลงเสียงไม่ได้");
            return false;
        }
        j.decoded = 0;
        return true;
    }

    // decode the song up to `upTo` frames (it is decoded from the start, ~100x faster than real time)
    bool decodeTo(Job &j, long long upTo, QString &err)
    {
        upTo = (std::min)(upTo, j.t->frames);
        if (j.decoded >= upTo)
            return true;
        if (!j.mx && !startDecoder(j, err))
            return false;
        if (j.mix.size() < size_t(j.t->frames) * 2)
            j.mix.assign(size_t(j.t->frames) * 2, 0);
        std::vector<float> chunk(size_t(AiVocalEngine::SR) * 2);
        while (j.decoded < upTo) {
            if (quit.load())
                return false;
            const DWORD got = BASS_ChannelGetData(j.mx, chunk.data(), DWORD(chunk.size() * sizeof(float)));
            if (got == DWORD(-1) || got == 0) {
                j.decoded = j.t->frames;        // the end (the rest stays silent)
                break;
            }
            const long long n = got / (2 * sizeof(float));
            for (long long i = 0; i < n && j.decoded + i < j.t->frames; ++i)
                for (int c = 0; c < 2; ++c) {
                    const float v = (std::max)(-1.0f, (std::min)(1.0f, chunk[size_t(i) * 2 + size_t(c)]));
                    j.mix[size_t(j.decoded + i) * 2 + size_t(c)] = qint16(std::lround(v * 32767.0f));
                }
            j.decoded += n;
        }
        return true;
    }

    // open the half-made files, or start them
    bool openJob(Job &j, const QString &newKey, QString &err)
    {
        StemTrack &t = *j.t;
        const QString f = t.file;
        if (!QFile::exists(f)) {
            err = QString::fromUtf8("ไม่พบไฟล์เพลง");
            return false;
        }
        if (hasPart(f) && loadPart(j))
            return j.opened = true;

        // new: the song's length, then empty files
        if (!startDecoder(j, err))
            return false;
        const QWORD len = BASS_ChannelGetLength(j.src, BASS_POS_BYTE);
        const double sec = (len == QWORD(-1)) ? -1.0 : BASS_ChannelBytes2Seconds(j.src, len);
        if (sec < 1.0) {
            err = QString::fromUtf8("ไฟล์ไม่มีเสียง หรือสั้นเกินไป");
            return false;
        }
        const long long frames = (long long)std::ceil(sec * AiVocalEngine::SR);
        const int nWin = int((frames + STEP - 1) / STEP);
        j.key = newKey;
        if (!j.wav.open(partPath(f), true, true) || !j.map.open(mapPath(f), true, true)) {
            err = QString::fromUtf8("เขียนไฟล์ไม่ได้: %1").arg(partPath(f));
            return false;
        }
        // WAV header + silent data
        const quint32 rate = AiVocalEngine::SR, chans = 4, bits = 16;
        const quint32 dataBytes = quint32(frames * StemTrack::FRAME_BYTES);
        QByteArray h;
        auto u32 = [&](quint32 v) { h.append(reinterpret_cast<const char *>(&v), 4); };
        auto u16 = [&](quint16 v) { h.append(reinterpret_cast<const char *>(&v), 2); };
        h.append("RIFF", 4); u32(36 + dataBytes); h.append("WAVE", 4);
        h.append("fmt ", 4); u32(16); u16(1); u16(quint16(chans)); u32(rate);
        u32(rate * chans * (bits / 8)); u16(quint16(chans * (bits / 8))); u16(quint16(bits));
        h.append("data", 4); u32(dataBytes);
        if (!j.wav.resize(StemTrack::WAV_HEADER + frames * StemTrack::FRAME_BYTES)
                || !j.wav.writeAt(0, h.constData(), DWORD(h.size()))) {
            err = QString::fromUtf8("พื้นที่ดิสก์ไม่พอสำหรับไฟล์เสียงที่แยกแล้ว");
            return false;
        }
        // map: header, done bytes, tails
        QByteArray mh(MAP_HEADER, 0);
        std::memcpy(mh.data(), "PTHKSTM1", 8);
        std::memcpy(mh.data() + 8, &frames, 8);
        std::memcpy(mh.data() + 16, &nWin, 4);
        const int step = STEP, xf = XF;
        std::memcpy(mh.data() + 20, &step, 4);
        std::memcpy(mh.data() + 24, &xf, 4);
        const QByteArray k = j.key.toLatin1().left(15);
        std::memcpy(mh.data() + 28, k.constData(), size_t(k.size()));
        if (!j.map.resize(tailsOffset(nWin) + (long long)nWin * 2 * XF * 4)
                || !j.map.writeAt(0, mh.constData(), MAP_HEADER)) {
            err = QString::fromUtf8("เขียนไฟล์ไม่ได้: %1").arg(mapPath(f));
            return false;
        }
        j.tails.assign(size_t(nWin) * 2 * XF, 0.0f);
        t.frames = frames;
        t.nWin = nWin;
        t.done.reset(new std::atomic<unsigned char>[size_t(nWin)]);
        for (int i = 0; i < nWin; ++i)
            t.done[size_t(i)].store(0);
        t.doneCount.store(0);
        t.ready.store(true, std::memory_order_release);
        return j.opened = true;
    }

    static long long tailsOffset(int nWin) { return MAP_HEADER + ((nWin + 7) / 8) * 8; }

    bool loadPart(Job &j)
    {
        StemTrack &t = *j.t;
        const QString f = t.file;
        if (!j.map.open(mapPath(f), true, false) || !j.wav.open(partPath(f), true, false))
            return false;
        char mh[MAP_HEADER];
        long long frames = 0;
        int nWin = 0, step = 0, xf = 0;
        if (!j.map.readAt(0, mh, MAP_HEADER) || std::memcmp(mh, "PTHKSTM1", 8) != 0)
            return false;
        std::memcpy(&frames, mh + 8, 8);
        std::memcpy(&nWin, mh + 16, 4);
        std::memcpy(&step, mh + 20, 4);
        std::memcpy(&xf, mh + 24, 4);
        if (step != STEP || xf != XF || frames <= 0 || nWin != int((frames + STEP - 1) / STEP)
                || j.wav.size() != StemTrack::WAV_HEADER + frames * StemTrack::FRAME_BYTES
                || j.map.size() < tailsOffset(nWin) + (long long)nWin * 2 * XF * 4)
            return false;
        j.key = QString::fromLatin1(mh + 28, int(strnlen(mh + 28, 16)));
        std::vector<unsigned char> d(static_cast<size_t>(nWin));
        j.tails.assign(size_t(nWin) * 2 * XF, 0.0f);
        if (!j.map.readAt(MAP_HEADER, d.data(), DWORD(nWin))
                || !j.map.readAt(tailsOffset(nWin), j.tails.data(), DWORD(j.tails.size() * 4)))
            return false;
        t.frames = frames;
        t.nWin = nWin;
        t.done.reset(new std::atomic<unsigned char>[size_t(nWin)]);
        int n = 0;
        for (int i = 0; i < nWin; ++i) {
            t.done[size_t(i)].store(d[size_t(i)] ? 1 : 0);
            n += d[size_t(i)] ? 1 : 0;
        }
        t.doneCount.store(n);
        t.ready.store(true, std::memory_order_release);
        return true;
    }

    // The next window. While a song plays: the window it will be in when this one is made (made
    // sooner, it would be passed already), on to the end, then from the start.
    int pickWindow(const Job &j, long long want) const
    {
        const StemTrack &t = *j.t;
        int from = 0;
        if (want >= 0) {
            double lead = winSec * 1.15 + 0.3;
            const long long need = want + (long long)(lead * AiVocalEngine::SR) + CHUNK;
            if (need > j.decoded)               // decoding up to there first (~150x real time)
                lead += double(need - j.decoded) / AiVocalEngine::SR / 150.0;
            from = int((std::min<long long>)((want + (long long)(lead * AiVocalEngine::SR)) / STEP, t.nWin - 1));
        }
        for (int k = from; k < t.nWin; ++k)
            if (!t.done[size_t(k)].load())
                return k;
        for (int k = 0; k < from; ++k)
            if (!t.done[size_t(k)].load())
                return k;
        return -1;
    }

    bool makeWindow(Job &j, int k, AiWindowSeparator &sep, std::vector<float> &win, std::vector<float> &out, QString &err)
    {
        StemTrack &t = *j.t;
        sepFailed = false;
        const long long s = (long long)k * STEP - TRIM;          // window start in the song
        if (!decodeTo(j, s + CHUNK, err))
            return quit.load() ? true : false;
        if (quit.load())
            return true;
        float peak = 0.0f;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < CHUNK; ++i) {
                const long long p = s + i;
                const float v = (p >= 0 && p < t.frames) ? j.mix[size_t(p) * 2 + size_t(c)] / 32768.0f : 0.0f;
                win[size_t(c) * CHUNK + size_t(i)] = v;
                peak = (std::max)(peak, std::fabs(v));
            }
        if (peak < 1e-4f)
            std::fill(out.begin(), out.end(), 0.0f);
        else {
            const DWORD t0 = GetTickCount();
            {
                std::lock_guard<std::mutex> lock(liveMx);
                live = &sep;
            }
            const bool done = sep.separate(win.data(), out.data());
            {
                std::lock_guard<std::mutex> lock(liveMx);
                live = nullptr;
            }
            if (!done) {
                err = sep.error();
                sepFailed = true;               // the model failed (not the decoding)
                return false;
            }
            const double took = (GetTickCount() - t0) / 1000.0;
            winSec = 0.7 * winSec + 0.3 * took;
            const double was = measSec.load();
            measSec.store(was < 0 ? took : 0.7 * was + 0.3 * took);
        }

        const bool prevDone = k > 0 && t.done[size_t(k - 1)].load();
        const bool nextDone = k + 1 < t.nWin && t.done[size_t(k + 1)].load();
        const long long first = (long long)k * STEP;
        const int n = int((std::min<long long>)(STEP, t.frames - first));
        std::vector<qint16> buf(size_t(n) * 4);
        for (int i = 0; i < n; ++i) {
            const long long p = first + i;
            for (int c = 0; c < 2; ++c) {
                float v = out[size_t(c) * CHUNK + size_t(TRIM + i)];
                if (prevDone && i < XF) {
                    const float r = float(i) / XF;
                    v = j.tails[(size_t(k - 1) * 2 + size_t(c)) * XF + size_t(i)] * (1.0f - r) + v * r;
                }
                const float mixv = j.mix[size_t(p) * 2 + size_t(c)] / 32768.0f;
                buf[size_t(i) * 4 + size_t(c)] = s16(v);
                buf[size_t(i) * 4 + 2 + size_t(c)] = s16(mixv - v);
            }
        }
        if (!j.wav.writeAt(StemTrack::WAV_HEADER + first * StemTrack::FRAME_BYTES, buf.data(), DWORD(buf.size() * 2))) {
            err = QString::fromUtf8("เขียนไฟล์เสียงที่แยกแล้วไม่ได้");
            return false;
        }
        // this window's tail: the cross-fade into window k+1
        float *tail = &j.tails[size_t(k) * 2 * XF];
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < XF; ++i)
                tail[size_t(c) * XF + size_t(i)] = out[size_t(c) * CHUNK + size_t(TRIM + STEP + i)];
        j.map.writeAt(tailsOffset(t.nWin) + (long long)k * 2 * XF * 4, tail, DWORD(2 * XF * 4));
        if (nextDone) {
            // window k+1 was made first: blend its start with this window's tail now
            const long long nf = first + STEP;
            const int m2 = int((std::min<long long>)(XF, t.frames - nf));
            if (m2 > 0) {
                std::vector<qint16> nb(size_t(m2) * 4);
                if (j.wav.readAt(StemTrack::WAV_HEADER + nf * StemTrack::FRAME_BYTES, nb.data(), DWORD(nb.size() * 2))) {
                    for (int i = 0; i < m2; ++i) {
                        const float r = float(i) / XF;
                        for (int c = 0; c < 2; ++c) {
                            const float raw = nb[size_t(i) * 4 + size_t(c)] / 32767.0f;
                            const float v = tail[size_t(c) * XF + size_t(i)] * (1.0f - r) + raw * r;
                            const float mixv = j.mix[size_t(nf + i) * 2 + size_t(c)] / 32768.0f;
                            nb[size_t(i) * 4 + size_t(c)] = s16(v);
                            nb[size_t(i) * 4 + 2 + size_t(c)] = s16(mixv - v);
                        }
                    }
                    j.wav.writeAt(StemTrack::WAV_HEADER + nf * StemTrack::FRAME_BYTES, nb.data(), DWORD(nb.size() * 2));
                }
            }
        }
        const unsigned char one = 1;
        j.map.writeAt(MAP_HEADER + k, &one, 1);
        t.done[size_t(k)].store(1, std::memory_order_release);
        t.doneCount.fetch_add(1);
        return true;
    }

    // all windows made: the part file becomes <file>.ai.wav
    void finish(const std::shared_ptr<Job> &job)
    {
        Job &j = *job;
        StemTrack &t = *j.t;
        j.wav.close();
        j.map.close();
        release(j);
        const QString f = t.file;
        const bool ok = MoveFileExW(reinterpret_cast<const wchar_t *>(partPath(f).utf16()),
                                    reinterpret_cast<const wchar_t *>(stemPath(f).utf16()),
                                    MOVEFILE_REPLACE_EXISTING) != 0;
        if (ok) {
            QFile::remove(mapPath(f));
            t.complete.store(true, std::memory_order_release);
        }
        {
            std::lock_guard<std::mutex> lock(m);
            if (!ok)
                j.failed = true;
            if (focus == job)
                focus.reset();
            background.removeAll(job);
        }
        if (onDone)
            onDone(f, ok, ok ? QString() : QString::fromUtf8("บันทึกไฟล์ไม่ได้: %1").arg(stemPath(f)));
    }

    static qint16 s16(float v)
    {
        v = v > 1.0f ? 1.0f : (v < -1.0f ? -1.0f : v);
        return qint16(v * 32767.0f);
    }

    mutable std::mutex m;
    std::condition_variable_any cv;
    QHash<QString, std::shared_ptr<Job>> jobs;
    std::shared_ptr<Job> focus, working;
    QList<std::shared_ptr<Job>> background;
    std::atomic<long long> focusFrame{0};
    double winSec = 4.0;                        // time to make one window (maker thread)
    std::atomic<double> measSec{-1.0};          // the same, only from windows really made here
    mutable std::mutex measMx;
    QString measWhat;                           // model and device of measSec
    std::atomic<int> maxThreads{0};
    bool sepFailed = false;                     // makeWindow failed in the model (maker thread)
    std::atomic<bool> backgroundOn{true};
    std::atomic<bool> paced{false};
    std::atomic<bool> yielding{false};
    std::mutex liveMx;
    AiWindowSeparator *live = nullptr;          // separating a window right now (for yieldToVideo)
    QString cfgModels, cfgKey = "light";
    bool cfgGpu = false;
    std::atomic<bool> quit{false};
    std::thread worker;
};

// ---- the player side: a DSP on the song's own (stereo) sound -------------------------------------
// Where the AI windows are made: music (+ the vocal level) from the stems. Elsewhere: the fast cut.
// Both paths have the same delay (the fast cut's), and the change between them glides (~30 ms).
#include "StemResampler.h"
class StemMixer
{
public:
    StemMixer(std::shared_ptr<StemTrack> t, int sampleRate)
        : track(std::move(t)), rate(sampleRate > 0 ? sampleRate : 44100), fast(rate)
    {
        lat = VocalRemover::latency();
        dl.assign(size_t(lat) * 2, 0.0f);
        dv.assign(size_t(lat), 0);
        rampStep = 1.0f / (0.03f * float(rate));
        ratio = double(AiVocalEngine::SR) / double(rate);
        resampler.prepare(ratio);
    }

    void setCut(bool on) { cut.store(on); }
    // where the AI sound is not made yet: the fast cut (true) or the plain sound, waiting (false)
    void setFallbackFast(bool on) { fallbackFast.store(on); }
    // false: this song uses the fast cut only (the AI cannot keep up on this PC)
    void setUseStems(bool on) { useStems.store(on); }
    void setLevels(float vocals, float music) { gV.store(vocals); gM.store(music); }
    // the source was moved (BASS_SYNC_SETPOS): its new position in frames
    void setPosition(long long frame)
    {
        pos.store(frame);
        jumped.store(true);
    }
    long long position() const { return pos.load(); }
    // the AI sound is heard now (for the status line)
    bool aiHeard() const { return heard.load(); }
    std::shared_ptr<StemTrack> stems() const { return track; }

    // interleaved stereo float at `rate`, in place (DSP thread)
    void process(float *s, int n)
    {
        if (n <= 0)
            return;
        if (jumped.exchange(false)) {           // after a jump the delayed sound belongs to the old place
            std::fill(dl.begin(), dl.end(), 0.0f);
            std::fill(dv.begin(), dv.end(), 0);
            validCount = 0;
            w = 0.0f;
        }
        const bool on = cut.load();
        // Once the AI sound was heard in this song, places without it get the fast cut, not the
        // voice: on a slow PC the AI fell behind and the song went loud / quiet with the voice.
        fast.setEnabled(on && (fallbackFast.load() || everHeard));
        const long long p0 = pos.fetch_add(n);
        dry.assign(s, s + size_t(n) * 2);
        fast.process(s, size_t(n));             // s = fast cut (or the plain sound), `lat` late

        // the stems for [p0, p0+n) (44.1 kHz frames, interpolated to the song's rate), usable when
        // made here and a little further (so a fade back to the fast cut ends before they stop)
        const long long fa = (long long)std::floor(p0 * ratio);
        const long long fb = (long long)std::floor((p0 + n) * ratio) + 2;
        const long long ahead = (long long)(0.04 * AiVocalEngine::SR);
        const bool valid = on && useStems.load() && track && track->frameReady(fa) && track->frameReady(fb + ahead);
        if (!valid && validCount == 0 && w == 0.0f) {
            for (int i = 0; i < n; ++i)         // AI not heard: keep the delay line in step
                pushDelay(0.0f, 0.0f, 0);
            heard.store(false);
            return;
        }
        if (valid)
            readStems(fa - StemResampler::Radius, fb + StemResampler::Radius);
        const float gv = gV.load(), gm = gM.load();
        for (int i = 0; i < n; ++i) {
            float aiL = 0.0f, aiR = 0.0f;
            if (valid) {
                const double f = (p0 + i) * ratio - double(fa);
                const long long i0 = (long long)f;
                float inst[2];
                resampler.stereo(rd.data() + (size_t(i0) + StemResampler::Radius) * 4, f - double(i0), inst);
                aiL = inst[0] * gm + (dry[size_t(i) * 2] - inst[0]) * gv;
                aiR = inst[1] * gm + (dry[size_t(i) * 2 + 1] - inst[1]) * gv;
            }
            float dL, dR;
            unsigned char ok;
            pushDelay(aiL, aiR, valid ? 1 : 0, &dL, &dR, &ok);
            const float target = (on && ok) ? 1.0f : 0.0f;
            w += (target > w) ? rampStep : -rampStep;
            w = w < 0.0f ? 0.0f : (w > 1.0f ? 1.0f : w);
            s[size_t(i) * 2] = dL * w + s[size_t(i) * 2] * (1.0f - w);
            s[size_t(i) * 2 + 1] = dR * w + s[size_t(i) * 2 + 1] * (1.0f - w);
        }
        heard.store(w > 0.5f);
        if (w > 0.5f)
            everHeard = true;
    }

private:
    // delay line for the AI sound (the fast cut's delay), with "usable" flags
    void pushDelay(float l, float r, unsigned char ok,
                   float *outL = nullptr, float *outR = nullptr, unsigned char *outOk = nullptr)
    {
        if (outL) *outL = dl[size_t(dpos) * 2];
        if (outR) *outR = dl[size_t(dpos) * 2 + 1];
        if (outOk) *outOk = dv[size_t(dpos)];
        validCount += int(ok) - int(dv[size_t(dpos)]);
        dl[size_t(dpos) * 2] = l;
        dl[size_t(dpos) * 2 + 1] = r;
        dv[size_t(dpos)] = ok;
        dpos = (dpos + 1) % lat;
    }

    StemResampler resampler;

    // stems frames [a, b) into rd (silent where not readable)
    void readStems(long long a, long long b)
    {
        const long long n = (std::max)(0LL, b - a);
        rd.assign(size_t(n) * 4, 0);
        if (!track || !track->ready.load(std::memory_order_acquire))
            return;
        if (!file.isOpen()) {
            const DWORD now = GetTickCount();
            if (now - lastTry < 500)
                return;
            lastTry = now;
            const QString f = track->file;
            // An older <file>.ai.wav (the copy downloaded again) is not read: held open, the new one
            // could not take its name when the AI finished ("บันทึกไฟล์ไม่ได้", 2026-12-12)
            if (!AiStemMaker::hasStems(f) || !file.open(AiStemMaker::stemPath(f), false, false))
                file.open(AiStemMaker::partPath(f), false, false);
            if (!file.isOpen())
                return;
        }
        const long long lo = (std::max)(0LL, a), hi = (std::min)(b, track->frames);
        if (hi <= lo)
            return;
        file.readAt(StemTrack::WAV_HEADER + lo * StemTrack::FRAME_BYTES, &rd[size_t(lo - a) * 4],
                    DWORD((hi - lo) * StemTrack::FRAME_BYTES));
    }

    std::shared_ptr<StemTrack> track;
    int rate;
    double ratio = 1.0;
    VocalRemover fast;
    int lat = 1024;
    std::vector<float> dl, dry;
    std::vector<unsigned char> dv;
    int dpos = 0, validCount = 0;
    std::atomic<bool> jumped{false}, heard{false};
    std::vector<qint16> rd;
    StemFile file;
    DWORD lastTry = 0;
    float w = 0.0f, rampStep = 0.001f;
    std::atomic<bool> cut{false}, fallbackFast{false}, useStems{true};
    bool everHeard = false;                     // DSP thread
    std::atomic<float> gV{0.0f}, gM{1.0f};
    std::atomic<long long> pos{0};
};

#endif // AISTEMS_H
