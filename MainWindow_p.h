// Private header shared by the MainWindow_*.cpp files: the includes they all need and
// two small diagnostics helpers. Not for use outside MainWindow.
#ifndef MAINWINDOW_P_H
#define MAINWINDOW_P_H

#include "Midi/VocalRemover.h"
#include "Widgets/BarButton.h"
#include <QMouseEvent>
#include "MainWindow.h"
#include "ui_MainWindow.h"

#include <QTime>
#include <QTimer>
#include <QCursor>
#include <QMenu>
#include <QFrame>
#include <QJsonObject>
#include <QJsonArray>
#include <QRadioButton>
#include <QHash>
#include <QSet>
#include <QActionGroup>
#include <QCloseEvent>
#include <QMessageBox>
#include <QDir>
#include <QDirIterator>
#include <QFileDialog>
#include <QFileInfo>
#include <QDataStream>
#include <QSaveFile>
#include <QProcess>
#include <QSettings>
#include <QWindow>
#include <QStandardPaths>
#include <QDateTime>
#include <QLocale>
#include <QComboBox>
#include <QLineEdit>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QApplication>
#include <functional>
#include <QElapsedTimer>
#include <QUuid>
#include <QDoubleSpinBox>
#include <QCheckBox>
#include <QSlider>
#include <QGroupBox>
#include <QGridLayout>
#include <QDialog>
#include <QClipboard>
#include <QListWidget>
#include <QInputDialog>
#include <QImageReader>
#include <QDesktopServices>
#include <QUrl>
#include <QTextCodec>
#include <QProgressDialog>
#include <QThread>
#include <QTextBrowser>
#include <bassmix.h>
#include <QMimeData>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <algorithm>
#include <cmath>

#include "Config.h"
#include "Theme.h"
#include "Utils.h"
#include "MedleyLoader.h"
#include "DrumPadsKey.h"
#include "SettingsDialog.h"
#include "Widgets/MixerAutoHide.h"
#include "Midi/MidiFile.h"
#include "Midi/HNKFile.h"
#include "Midi/AsioOutput.h"
#include "Dialogs/AboutDialog.h"
#include "Dialogs/LockSoundfontDialog.h"
#include "Dialogs/MasteringDialog.h"
#include "PTHKCore.h"
#include "Dialogs/MapSoundfontDialog.h"
#include "Dialogs/MultiSoundfontDialog.h"
#include "SongFormats.h"
#include "Dialogs/MapChannelDialog.h"
#include "Dialogs/BusDialog.h"
#include "Dialogs/SpeakerDialog.h"
#include <QToolTip>
#include <QCursor>
#ifndef __linux__
#include "BASSFX/VSTFX.h"
#include "Vst3/BassVst3.h"
#include <QScreen>
#include <QGuiApplication>
#endif
#include "Dialogs/Equalizer31BandDialog.h"
#include "Dialogs/Chorus2Dialog.h"
#include "Widgets/MenuIcons.h"
#include "Dialogs/Reverb2Dialog.h"
#include "Dialogs/DeleteSongDialog.h"
#include "Dialogs/MedleyDialog.h"
// Developer timing logs: only when "debug-logs.txt" is next to the exe.
inline bool timingLogsOn()
{
    static const int on = QFile::exists(QCoreApplication::applicationDirPath() + "/debug-logs.txt") ? 1 : 0;
    return on == 1;
}

#include <condition_variable>
#include <mutex>
#include <thread>

// ui-timing.log next to the exe: UI stalls and search times (diagnostics).
// Written by its own thread into a file kept open: opening and closing the file for each line on
// the UI thread stalled the screen on a USB hard disk (a close waited ~1 s, 2026-12-12).
inline void uiLog(const QString &line)
{
    if (!timingLogsOn())
        return;
    struct Writer {
        std::mutex mu;
        std::condition_variable cv;
        QByteArray pending;
        const QString path = QCoreApplication::applicationDirPath() + "/ui-timing.log";
        void run()
        {
            QFile f(path);
            f.open(QIODevice::Append | QIODevice::Text);
            for (;;) {
                QByteArray chunk;
                {
                    std::unique_lock<std::mutex> lock(mu);
                    cv.wait(lock, [this]() { return !pending.isEmpty(); });
                    chunk.swap(pending);
                }
                if (f.isOpen()) {
                    f.write(chunk);
                    f.flush();
                }
            }
        }
    };
    // never freed: the thread lives until the program ends
    static Writer *w = []() {
        Writer *n = new Writer;
        std::thread([n]() { n->run(); }).detach();
        return n;
    }();
    const QByteArray text = (QTime::currentTime().toString("hh:mm:ss.zzz ") + line + QChar(10)).toUtf8();
    {
        std::lock_guard<std::mutex> lock(w->mu);
        w->pending += text;
    }
    w->cv.notify_one();
}

#include "Midi/AiStems.h"
#include "PerfMode.h"
#include "Midi/AudioBandMeter.h"
#include "SibBackfill.h"
#include "LyricsIndex.h"
#include "Dialogs/DuplicateSongsDialog.h"
#include "Dialogs/EasyMedleyDialog.h"
#include "Dialogs/SongListsDialog.h"
#include "Dialogs/YouTube.h"
#include "Midi/YtAudio.h"
#include "Midi/AiVocal.h"
#include "Midi/MicInput.h"
#include "Midi/SongLevel.h"
#include "Dialogs/SoundPadsDialog.h"
#include "Dialogs/SoundFxManager.h"
#include "Dialogs/EventSoundsDialog.h"
#include "Dialogs/PortableDriveDialog.h"
#include "Dialogs/TickerDialog.h"
#include "IdleSmart.h"
#include "Dialogs/ShopModeDialog.h"     // (uses IdleSmart)
#include "Widgets/TickerBar.h"
#include "Widgets/CheerOverlay.h"
#include "Widgets/SearchPanel.h"
#include <QThreadPool>
#include "Midi/OutputRecorder.h"
#include "Dmx/DmxLights.h"
#include <QSerialPortInfo>
#include <QSpinBox>
#include <QFormLayout>
#include <QDialogButtonBox>
#include "Remote/RemoteServer.h"
#include "Remote/RemoteDialog.h"
#include "Remote/SongRequestServer.h"
#include "Remote/RoomCrypto.h"

#ifndef __linux__
#include "Dialogs/VSTDirsDialog.h"
#include "Updater.h"
#include <QProgressDialog>
#include <QThread>
#include <QPointer>
#include <thread>
#endif

// A full path of its own (drive letter or network share). Video / MP3 songs are kept relative to
// their folder ("/YouTube/clip.mp4"), and QFileInfo::isAbsolute() is true for those on Windows too.
inline bool isFullPath(const QString &p)
{
    return (p.size() >= 3 && p.at(1) == ':') || p.startsWith("//") || p.startsWith("\\\\");
}

#endif // MAINWINDOW_P_H
