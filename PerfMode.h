// Low-spec mode: how much heavy work this PC can take. Detected at start from the CPU threads, the
// RAM, a graphics card the AI can use and the AI speed measured on this PC (speedtest.ini); the
// operator can choose the level in the settings (PerfMode: 0 auto, 1 normal, 2 save, 3 low).
//   normal: everything as set
//   save:   light AI model, 2 songs prepared ahead, YouTube pictures up to 480p, no "load all" soundfonts
//   low:    as save + 1 song ahead, 360p, 2 AI threads, linear (not sinc) interpolation
// What was chosen is written to the settings (Perf/Level, Perf/Detected, Perf/Spec).
#ifndef PERFMODE_H
#define PERFMODE_H

#include "Config.h"

#include <QCoreApplication>
#include <QFile>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QSysInfo>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dxgi.h>

#include <algorithm>
#include <thread>

namespace PerfMode {

enum Level { Normal = 0, Save = 1, Low = 2 };

struct Spec
{
    int threads = 0;
    int ramMB = 0;
    bool gpu = false;           // a real graphics card and DirectML.dll next to the program
    QString gpuName;
    double aiSec = -1.0;        // light model, one window (~5.76 s of song), fastest device here
};

inline Spec &spec() { static Spec s; return s; }
inline int &detectedRef() { static int d = Normal; return d; }
inline int &levelRef() { static int l = Normal; return l; }
inline int detected() { return detectedRef(); }
inline int level() { return levelRef(); }
inline int &choiceRef() { static int c = 0; return c; }
inline int choice() { return choiceRef(); }   // 0 auto, 1 normal, 2 save, 3 low

inline const char *key(int l) { return l == Low ? "low" : l == Save ? "save" : "normal"; }
inline QString name(int l)
{
    return QString::fromUtf8(l == Low ? "ต่ำมาก" : l == Save ? "ประหยัด" : "ปกติ");
}

// this PC, for settings keys that must not travel with a portable copy
inline QString pcId() { return QString::fromLatin1(QSysInfo::machineUniqueId().toHex().left(16)); }

inline bool findGpu(QString *gpuName)
{
    typedef HRESULT(WINAPI * CreateFn)(REFIID, void **);
    HMODULE h = LoadLibraryW(L"dxgi.dll");
    if (!h)
        return false;
    CreateFn create = reinterpret_cast<CreateFn>(GetProcAddress(h, "CreateDXGIFactory1"));
    IDXGIFactory1 *f = nullptr;
    bool found = false;
    if (create && SUCCEEDED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&f))) && f) {
        IDXGIAdapter1 *a = nullptr;
        for (UINT i = 0; !found && f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 d;
            // not the software renderer ("Microsoft Basic Render Driver", vendor 0x1414)
            if (SUCCEEDED(a->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && d.VendorId != 0x1414) {
                found = true;
                if (gpuName)
                    *gpuName = QString::fromWCharArray(d.Description).trimmed();
            }
            a->Release();
        }
        f->Release();
    }
    return found;           // dxgi.dll stays loaded (Qt uses it anyway)
}

// the AI speed test of this PC (AiVocalEngine::selectModel): light model, fastest device
inline double aiSpeed(const QString &modelsDir, bool gpu)
{
    QSettings ini(modelsDir + "/speedtest.ini", QSettings::IniFormat);
    ini.beginGroup(pcId());
    double light = -1.0, hq = -1.0;
    for (const QString &k : ini.childKeys()) {
        if (k.endsWith("-gpu") && !gpu)
            continue;
        const double v = ini.value(k).toDouble();
        if (v <= 0)
            continue;
        double &best = k.startsWith("light-") ? light : hq;
        if (best < 0 || v < best)
            best = v;
    }
    // only the heavy model measured: the light one takes at most about half of it
    return light > 0 ? light : (hq > 0 ? hq * 0.5 : -1.0);
}

inline int autoLevel(const Spec &s)
{
    const double step = 5.76;               // seconds of song per AI window
    // RAM as Windows reports it (an 8 GB PC with graphics in the CPU shows ~7 GB)
    if (s.threads <= 4 || s.ramMB < 5632 || (s.aiSec > 0 && s.aiSec > step * 0.85))
        return Low;
    if (s.threads < 12 || s.ramMB < 11 * 1024 || s.aiSec > 2.5)
        return Save;
    return Normal;
}

inline QString describe(const Spec &s)
{
    return QString("%1 threads, RAM %2 GB, GPU %3, AI light %4")
        .arg(s.threads).arg(s.ramMB / 1024.0, 0, 'f', 1)
        .arg(s.gpu ? s.gpuName : QString("none"))
        .arg(s.aiSec > 0 ? QString::number(s.aiSec, 'f', 2) + " s per window" : QString("not measured"));
}

// Thai text for the settings page
inline QString describeThai(const Spec &s)
{
    QString t = QString::fromUtf8("%1 เธรด, RAM %2 GB, การ์ดจอ: %3")
                    .arg(s.threads).arg(s.ramMB / 1024.0, 0, 'f', 1)
                    .arg(s.gpu ? s.gpuName : QString::fromUtf8("ไม่มี"));
    if (s.aiSec > 0)
        t += QString::fromUtf8(", AI %1 วินาที/ช่วง").arg(s.aiSec, 0, 'f', 2);
    return t;
}

inline void applyChoice(int c)
{
    choiceRef() = qBound(0, c, 3);
    levelRef() = choiceRef() == 0 ? detected() : choiceRef() - 1;
    QSettings st(Config::CONFIG_APP_FILE_PATH, QSettings::IniFormat);
    st.setValue("PerfMode", choiceRef());
    st.setValue("Perf/Level", key(level()));
    st.setValue("Perf/Detected", key(detected()));
    st.setValue("Perf/Spec", describe(spec()));
}

// At start (fast: no AI run, it reads the speed the AI measured before)
inline void init(const QString &modelsDir)
{
    Spec s;
    s.threads = (std::max)(1, int(std::thread::hardware_concurrency()));
    MEMORYSTATUSEX ms = {};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms))
        s.ramMB = int(ms.ullTotalPhys / (1024 * 1024));
    s.gpu = findGpu(&s.gpuName) && QFile::exists(QCoreApplication::applicationDirPath() + "/DirectML.dll");
    s.aiSec = aiSpeed(modelsDir, s.gpu);
    spec() = s;
    detectedRef() = autoLevel(s);
    applyChoice(QSettings(Config::CONFIG_APP_FILE_PATH, QSettings::IniFormat).value("PerfMode", 0).toInt());
}

// ---- what each level allows ----
inline QString aiModel(const QString &chosen) { return level() >= Save ? QString("light") : chosen; }
inline int queueAhead() { return level() == Low ? 1 : level() == Save ? 2 : 5; }
inline int maxCopyHeight() { return level() == Low ? 360 : level() == Save ? 480 : 100000; }
inline bool loadAllSoundfonts(bool chosen) { return chosen && level() == Normal; }
inline bool sinc(bool chosen) { return chosen && level() != Low; }
inline int aiMakerThreads() { return level() == Low ? 2 : 0; }     // 0 = the usual
// online YouTube picture: medium (360p) < large (480p) < hd720 < hd1080
inline QString onlineQuality(const QString &chosen)
{
    static const QStringList order = { "medium", "large", "hd720", "hd1080" };
    const int cap = level() == Low ? 0 : level() == Save ? 1 : 3;
    const int i = order.indexOf(chosen);
    return (i > cap) ? order[cap] : chosen;
}

} // namespace PerfMode

#endif // PERFMODE_H
