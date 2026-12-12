#ifndef SETTINGSBATCH_H
#define SETTINGSBATCH_H

// QSettings calls recorded first, written later: a periodic save can then see that nothing
// changed (no write at all), and the write can run off the screen's thread. Every QSettings
// write ends in FlushFileBuffers; on a portable USB hard disk that waited seconds (2026-12-12).

#include <QSettings>
#include <QDataStream>
#include <QVector>
#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <thread>

class SettingsBatch
{
public:
    void setValue(const QString &key, const QVariant &v) { ops.push_back({ Set, key, v, 0 }); }
    void beginGroup(const QString &g) { ops.push_back({ Group, g, QVariant(), 0 }); }
    void endGroup() { ops.push_back({ EndGroup, QString(), QVariant(), 0 }); }
    void beginWriteArray(const QString &name, int size = -1) { ops.push_back({ WriteArray, name, QVariant(), size }); }
    void setArrayIndex(int i) { ops.push_back({ Index, QString(), QVariant(), i }); }
    void endArray() { ops.push_back({ EndArray, QString(), QVariant(), 0 }); }

    // the same calls, the same values: the same bytes
    QByteArray fingerprint() const
    {
        QByteArray b;
        QDataStream ds(&b, QIODevice::WriteOnly);
        for (const Op &o : ops)
            ds << qint32(o.kind) << o.name << o.value << qint32(o.n);
        return b;
    }

    void applyTo(QSettings &st) const
    {
        for (const Op &o : ops) {
            switch (o.kind) {
            case Set: st.setValue(o.name, o.value); break;
            case Group: st.beginGroup(o.name); break;
            case EndGroup: st.endGroup(); break;
            case WriteArray: st.beginWriteArray(o.name, o.n); break;
            case Index: st.setArrayIndex(o.n); break;
            case EndArray: st.endArray(); break;
            }
        }
    }

    void writeTo(const QString &file) const
    {
        QSettings st(file, QSettings::IniFormat);
        applyTo(st);
    }

    // Settings writes in order on one worker thread; wait = the caller waits for its own write
    // (and so for any write queued before it).
    static void write(std::function<void()> work, bool wait)
    {
        static Worker *w = new Worker;     // never freed: a write may still run as the program ends
        auto task = std::make_shared<std::packaged_task<void()>>(std::move(work));
        std::future<void> f = task->get_future();
        {
            std::lock_guard<std::mutex> lock(w->m);
            w->jobs.push_back([task]() { (*task)(); });
        }
        w->cv.notify_one();
        if (wait)
            f.wait();
    }

private:
    enum Kind { Set, Group, EndGroup, WriteArray, Index, EndArray };
    struct Op { Kind kind; QString name; QVariant value; int n; };
    QVector<Op> ops;

    struct Worker
    {
        std::mutex m;
        std::condition_variable cv;
        std::deque<std::function<void()>> jobs;
        Worker()
        {
            std::thread([this]() {
                for (;;) {
                    std::function<void()> job;
                    {
                        std::unique_lock<std::mutex> lock(m);
                        cv.wait(lock, [this]() { return !jobs.empty(); });
                        job = std::move(jobs.front());
                        jobs.pop_front();
                    }
                    job();
                }
            }).detach();
        }
    };
};

#endif // SETTINGSBATCH_H
