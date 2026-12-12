#ifndef USBDISKAWAKE_H
#define USBDISKAWAKE_H

// A portable USB hard disk stops spinning when left quiet (power plan or its own timer). MIDI songs play from
// memory, so between songs the disk slept, and the next song's file check / read / settings
// write on the screen's thread waited for it to spin up: the window stood still ~3 s at every
// idle song (2026-12-12; this PC turns disks off after 30 s idle, a wake took 2.5 s). A small read straight from the disk (no Windows cache) every 15 s
// keeps it spinning. Only for files on a USB disk.

#include <QString>
#include <QStringList>
#include <functional>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <winioctl.h>

namespace UsbDiskAwake {

inline bool onUsbDisk(const QString &file)
{
    const QString root = file.left(2);                  // "E:"
    if (root.size() != 2 || root.at(1) != QLatin1Char(':'))
        return false;
    const std::wstring dev = (QStringLiteral("\\\\.\\") + root).toStdWString();
    HANDLE h = CreateFileW(dev.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    STORAGE_PROPERTY_QUERY q = {};
    q.PropertyId = StorageDeviceProperty;
    q.QueryType = PropertyStandardQuery;
    BYTE buf[1024] = {};
    DWORD got = 0;
    bool usb = false;
    if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof q, buf, sizeof buf, &got, nullptr)
        && got >= sizeof(STORAGE_DEVICE_DESCRIPTOR))
        usb = reinterpret_cast<STORAGE_DEVICE_DESCRIPTOR *>(buf)->BusType == BusTypeUsb;
    CloseHandle(h);
    return usb;
}

// files = big files on the disks to keep awake (one per disk is enough); log(line) is called
// from the worker thread
inline void start(const QStringList &files, std::function<void(const QString &)> log)
{
    std::thread([files, log]() {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        std::vector<std::wstring> keep;
        QStringList drives;
        for (const QString &f : files) {
            const QString d = f.left(2).toUpper();
            if (drives.contains(d) || !onUsbDisk(f))
                continue;
            drives << d;
            keep.push_back(QString(f).replace('/', '\\').toStdWString());
        }
        if (keep.empty())
            return;
        if (log)
            log(QStringLiteral("USB disk kept awake: ") + drives.join(QStringLiteral(", ")));
        void *buf = VirtualAlloc(nullptr, 4096, MEM_COMMIT, PAGE_READWRITE);   // sector-aligned
        unsigned long long step = 0;
        for (;;) {
            for (const std::wstring &f : keep) {
                HANDLE h = CreateFileW(f.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                       nullptr, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING, nullptr);
                if (h == INVALID_HANDLE_VALUE)
                    continue;
                LARGE_INTEGER size = {};
                GetFileSizeEx(h, &size);
                const long long blocks = size.QuadPart / 4096;
                if (blocks > 0) {
                    // a different place each time: the disk's own cache does not answer it
                    LARGE_INTEGER off;
                    off.QuadPart = (long long)((step * 7919ULL) % (unsigned long long)blocks) * 4096;
                    const ULONGLONG t0 = GetTickCount64();
                    DWORD got = 0;
                    if (SetFilePointerEx(h, off, nullptr, FILE_BEGIN))
                        ReadFile(h, buf, 4096, &got, nullptr);
                    const ULONGLONG ms = GetTickCount64() - t0;
                    if (ms > 1000 && log)
                        log(QStringLiteral("USB disk was asleep: woke in %1 ms").arg(ms));
                }
                CloseHandle(h);
            }
            ++step;
            Sleep(15000);     // Windows power plan here: "turn off hard disk after" 30 s
        }
    }).detach();
}

} // namespace UsbDiskAwake

#else
namespace UsbDiskAwake {
inline void start(const QStringList &, std::function<void(const QString &)>) {}
}
#endif

#endif // USBDISKAWAKE_H
