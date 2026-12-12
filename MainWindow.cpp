// MainWindow: construction / destruction, play(), help.
// The rest of MainWindow is split by topic into MainWindow_*.cpp (see CLAUDE.md).
#include "MainWindow_p.h"
#include <QBuffer>
#include <windows.h>
#include <psapi.h>

MainWindow::MainWindow(QWidget *parent) :
    QMainWindow(parent),
    ui(new Ui::MainWindow)
{
    // Low-spec mode (PerfMode.h): this PC's level, before the soundfonts and the AI are set up
    PerfMode::init(QFileInfo(YtTools::toolsDir()).absolutePath() + "/models");
    uiLog(QString("PC level: %1 (detected %2, setting %3) - %4")
          .arg(PerfMode::key(PerfMode::level()), PerfMode::key(PerfMode::detected()))
          .arg(PerfMode::choice()).arg(PerfMode::describe(PerfMode::spec())));

    // List audio device and Init BASS
    {
        QMap<int, QString> dvs;
        int a, count=0;
        BASS_DEVICEINFO info;
        for (a=0; BASS_GetDeviceInfo(a, &info); a++)
        {
            #ifdef __linux__
            if (info.flags&BASS_DEVICE_ENABLED && BASS_Init(a, 44100, BASS_DEVICE_SPEAKERS, NULL, NULL)) { // device is enabled
                dvs[a] =  QString(info.name);
                count++; // count it
            }
            #else
            if (info.flags&BASS_DEVICE_ENABLED) { // device is enabled
                BASS_Init(a, 44100, BASS_DEVICE_SPEAKERS, NULL, NULL);
                dvs[a] =  QString(info.name);
                count++; // count it
            }
            #endif
        }
        MidiSynthesizer::audioDevices(dvs);
    }

    BASS_SetDevice(1);
    BASS_FX_GetVersion();

    auto concurentThreadsSupported = Utils::concurentThreadsSupported();
    float nVoices = (concurentThreadsSupported > 1) ? 500 : 256;

    BASS_SetConfig(BASS_CONFIG_BUFFER, 100);
    BASS_SetConfig(BASS_CONFIG_UPDATEPERIOD, 10);
    BASS_SetConfig(BASS_CONFIG_MIDI_VOICES, nVoices);
    // not with "load all" soundfonts: they stay in memory (see MidiSynthesizer::compactSoundfont)
    BASS_SetConfig(BASS_CONFIG_MIDI_COMPACT,
                   !PerfMode::loadAllSoundfonts(QSettings(Config::CONFIG_APP_FILE_PATH, QSettings::IniFormat).value("SynthSoundfontsLoadAll", false).toBool()));
    // End Init BASS


    bgWidget = new Background(this);
    videoWidget = new FrameVideoWidget(this);  // karaoke video songs: above the background, below the lyrics
    videoWidget->hide();
    videoWidget->onFrameShown = [this](const QImage &img) {     // mirror on the 2nd screen
        if (secondLyr != nullptr && videoActive && !mediaIsAudio) {
            QPixmap sharedPm = QPixmap::fromImage(img);
            videoWidget->setPixmap(sharedPm);
            secondMonitor->setVideoPixmap(sharedPm);
        }
    };
    lyrWidget = new LyricsWidget(this);
    updateDetail = new Detail(this);

    ui->setupUi(this);
    uiLog("start-up: main window: screen built");

    #ifdef _WIN32
    taskbarButton = new QWinTaskbarButton();
    #endif

    settings = new QSettings(Config::CONFIG_APP_FILE_PATH, QSettings::IniFormat);

    // lang
    QString lang = settings->value("Language", "th").toString();
    if (lang == "en")
        setEngLang();

    const QString appSongs = QDir::fromNativeSeparators(qApp->applicationDirPath()) + "/Songs";
    const bool useAppSongs = Config::isPortableMode() || !appSongs.contains("Program Files", Qt::CaseInsensitive);
    QString ncn = Config::relocatePath(settings->value("NCNPath", appSongs + "/NCN").toString());
    settings->setValue("NCNPath", ncn);
    QString hnk = Config::relocatePath(settings->value("HNKPath", appSongs + "/HNK").toString());
    settings->setValue("HNKPath", hnk);
    // (default under Music: the program folder in Program Files is not writable for "Add songs")
    QString kar = settings->value("KARPath", QStandardPaths::writableLocation(QStandardPaths::MusicLocation)
                                            + "/PTHK Karaoke Songs/KAR").toString();

    db = new SongDatabase();
    uiLog("start-up: main window: song database open");
    kar = Config::relocatePath(useAppSongs && !settings->contains("KARPath") ? (appSongs + "/KAR") : kar);
    settings->setValue("KARPath", kar);
    // a new install: a "SIB" folder next to the KAR one (the old default was the developer's own folder)
    QString sib = Config::relocatePath(settings->value("SIBPath", QFileInfo(kar).dir().absoluteFilePath("SIB")).toString());
    settings->setValue("SIBPath", sib);
    db->setNcnPath(ncn);
    db->setHNKPath(hnk);
    db->setKarPath(kar);
    db->setSibPath(sib);
    // songs found next to the program on the first start (Config::autoBindAppFolders): add them
    if (settings->value("AutoSetup/ScanSongs", false).toBool()) {
        settings->remove("AutoSetup/ScanSongs");
        QTimer::singleShot(4000, this, [this]() {
            if (db->isRunning())
                return;
            uiLog("auto set-up: songs next to the program -> filling the song database");
            ui->detail->setDetail(tr("พบเพลงในโฟลเดอร์ Songs"), tr("กำลังเพิ่มเพลงเข้าฐานข้อมูล ใช้ได้เลยระหว่างนี้"));
            ui->detail->show();
            detailTimer->start(6000);
            db->setUpdateType(UpdateType::UpdateAll);
            db->start();
        });
    }
    // (the file first: reading every SIB path just to see if there is one took time at each start)
    if (QFile::exists("D:/REA/SIBSIB KARAOKE/DATA/sibsib_songs.dat") && !db->hasSongType("SIB")) {
        db->importSibDatabase("D:/REA/SIBSIB KARAOKE/DATA/sibsib_songs.dat", sib);
    }


    timer1 = new QTimer();
    timer2 = new QTimer();
    timer2->setSingleShot(true);

    positionTimer = new QTimer(this);
    positionTimer->setInterval(80); // 12.5 FPS for slider and background, saving GUI cycles

    lyricsTimer = new QTimer(0);
    lyricsTimer->setTimerType(Qt::PreciseTimer);
    lyricsTimer->setInterval(25); // 40 FPS for smooth lyrics sweep

    detailTimer = new QTimer();
    detailTimer->setSingleShot(true);

    uiLog("start-up: main window: before the player");
    player = new MidiPlayer();
    uiLog("start-up: main window: player made");

    locale = QLocale(QLocale::English, QLocale::UnitedStates);

    { // Channel Mixer
        bool lck = false; settings->setValue("ChMixLock", false);

        ui->chMix->setLock(lck);
        ui->chMix->setPlayer(player);

        if (lck) {
            ui->chMix->setLock(true);
            ui->chMix->hide();
            ui->expandChMix->hide();
        }
        else {
            ui->chMix->setLock(false);
            ui->chMix->hide();
            ui->expandChMix->hide();
        }

        connect(ui->chMix, SIGNAL(lockChanged(bool)), this, SLOT(onChMixLockChanged(bool)));
        connect(ui->chMix, SIGNAL(mouseLeaved()), this, SLOT(onChMixMouseLeaved()));
    }


    { // UI window size
        int sTime = settings->value("SearchTimeout", 15).toInt();     // long enough to read the list
        int pTime = settings->value("PlaylistTimeout", 5).toInt();
        setSearchTimeout(sTime);
        setPlaylistTimeout(pTime);

        bool removeList  = settings->value("RemoveFromPlaylist", true).toBool();
        bool aPlayNext   = settings->value("AutoPlayNext", true).toBool();
        remove_playlist = removeList;
        auto_playnext = aPlayNext;

        // default: the PTHK Karaoke stage picture (built in), also when the chosen picture
        // is missing (e.g. another computer, or a flash drive without that file)
        int bg = settings->value("BackgroundType", int(Background::Image)).toInt();
        QString bgColor = settings->value("BackgroundColor", "#515151").toString();
        QString bgImg = Config::relocatePath(settings->value("BackgroundImage", "").toString());
        if (bgImg.isEmpty() || !QFile::exists(bgImg))
            bgImg = QStringLiteral(":/Images/default-background.png");
        bgWidget->setBackgroundType((Background::BackgroundType)bg);
        bgWidget->setBackgroundColor(bgColor);
        bgWidget->setBackgroundImage(bgImg);
        if (bg == Background::Video)
            bgWidget->setBackgroundVideoDir(Config::relocatePath(settings->value("BackgroundVideoDir", "").toString()));
        if (bg == Background::Slideshow)
            applySlideshowFromSettings(bgWidget);

        int w       = settings->value("WindowWidth", this->minimumWidth()).toInt();
        int h       = settings->value("WindowHeight", this->minimumHeight()).toInt();
        bool maximum= settings->value("WindowMaximized", true).toBool();
        bool full   = settings->value("WindowFullScreen", false).toBool();

        this->resize(w, h);
        // applied by showSavedWindowState() when main() shows the player window
        startMaximized = maximum;
        startFullScreen = full;
    }


    { // Player
        int vl      = settings->value("MidiVolume", 50).toInt();
        bool lDrum  = settings->value("MidiLockDrum", false).toBool();
        bool lSnare = settings->value("MidiLockSnare", false).toBool();
        bool lKick  = settings->value("MidiLockKick", false).toBool();
        bool lBass  = settings->value("MidiLockBass", false).toBool();
        int synBuf  = settings->value("SynthBuffer", 100).toInt();

        BASS_SetConfig(BASS_CONFIG_BUFFER, synBuf);
        player->setVolume(vl);
        player->setMasterMute(settings->value("MasterMute", false).toBool());
        player->midiSynthesizer()->setIgnoreDrumPitch(settings->value("IgnoreDrumPitch", true).toBool());

        // MIDI out / in / channels by port name (MainWindow_Midi.cpp), then every 2 s: works whichever
        // starts first, PTHK or loopMIDI / the other karaoke program. Instruments follow once the
        // mixer has loaded its settings (the same timer).
        applyMidiRouting();
        QTimer *midiRouteTimer = new QTimer(this);
        midiRouteTimer->setInterval(2000);
        connect(midiRouteTimer, &QTimer::timeout, this, [this]() { applyMidiRouting(); });
        midiRouteTimer->start();

        if (lDrum) {
            int ldNum = settings->value("MidiLockDrumNumber", 0).toInt();
            player->setLockDrum(true, ldNum);
        }
        if (lSnare) {
            int lsNum = settings->value("MidiLockSnareNumber", 38).toInt();
            player->setLockSnare(true, lsNum);
        }
        if (lKick) {
            int lkNum = settings->value("MidiLockKickNumber", 36).toInt();
            player->setLockKick(true, lkNum);
        }
        if (lBass) {
            int lbNum = settings->value("MidiLockBassNumber", 32).toInt();
            player->setLockBass(true, lbNum);
        }


        connect(player, SIGNAL(finished()), this, SLOT(onPlayerThreadFinished()));
        connect(player, SIGNAL(bpmChanged(int)), ui->rhmWidget, SLOT(setBpm(int)));

        connect(player, SIGNAL(nextMedleyStarted()), lyricsTimer, SLOT(stop()));
        connect(player, SIGNAL(nextMedleyStarted()), this, SLOT(onNextMedleyStarted()));
        connect(player, SIGNAL(nextMedleyStarted()), this, SLOT(switchMedleyLyrics()));
        connect(player, SIGNAL(nextMedleyStarted()), this, SLOT(switchMedleyLyrics2()));
        connect(player, SIGNAL(nextMedleyAfterStarted()), lyricsTimer, SLOT(start()));
        connect(player, SIGNAL(nextMedleyAfterStarted()), this, SLOT(onNextMedleyAfterStarted()));
        connect(player, SIGNAL(medleyCountIn(int,int,int,int)), this, SLOT(onMedleyCountIn(int,int,int,int)));
    }


    { // Synth
        MidiSynthesizer *synth = player->midiSynthesizer();

        // Audio out. The device is remembered by number and by name: on another computer (a copied
        // folder, a portable drive) the numbers differ, so the name decides; a device this computer
        // does not have = the computer's default output (never silence).
        auto bassName = [](int dev) {
            BASS_DEVICEINFO i;
            return (dev > 0 && BASS_GetDeviceInfo(DWORD(dev), &i) && (i.flags & BASS_DEVICE_ENABLED)) ? QString(i.name) : QString();
        };
        auto bassDefault = []() {
            BASS_DEVICEINFO i;
            for (DWORD d = 1; BASS_GetDeviceInfo(d, &i); ++d)
                if ((i.flags & BASS_DEVICE_ENABLED) && (i.flags & BASS_DEVICE_DEFAULT))
                    return int(d);
            return 1;
        };
        int aout = settings->value("SynthDefaultDevice", 1).toInt();
        {
            const QString want = settings->value("SynthDefaultDeviceName").toString();
            if (!want.isEmpty() && bassName(aout) != want) {
                int found = -1;
                BASS_DEVICEINFO i;
                for (DWORD d = 1; BASS_GetDeviceInfo(d, &i); ++d)
                    if ((i.flags & BASS_DEVICE_ENABLED) && QString(i.name) == want) { found = int(d); break; }
                aout = found > 0 ? found : bassDefault();
                uiLog(QString("audio out: \"%1\" %2 -> device %3 (%4)").arg(want)
                      .arg(found > 0 ? "has another number here" : "not on this computer")
                      .arg(aout).arg(bassName(aout)));
            } else if (bassName(aout).isEmpty()) {
                aout = bassDefault();       // that number is not a device here
            }
        }
        synth->setDefaultDevice(aout);

        // ASIO output (optional, -1 = normal Windows device); also found again by its driver name
        int asio = settings->value("AsioDevice", -1).toInt();
        {
            const QStringList drivers = AsioOutput::devices();
            const QString want = settings->value("AsioDeviceName").toString();
            if (asio >= 0 && !want.isEmpty() && (asio >= drivers.count() || drivers[asio] != want)) {
                const int found = drivers.indexOf(want);
                uiLog(QString("ASIO: \"%1\" %2").arg(want).arg(found >= 0 ? "found again" : "not on this computer: normal output"));
                asio = found;
            }
        }
        if (asio >= AsioOutput::devices().count())
            asio = -1;
        if (AsioOutput::crashedLastStart()) {          // the driver hung / crashed the last time: start on the normal device
            asio = -1;
            settings->setValue("AsioDevice", -1);
        }
        AsioOutput::setPairMask(settings->value("AsioPairMask", 1).toUInt());
        AsioOutput::setSpeakerSplit(settings->value("AsioSpeakerSplit", false).toBool());
        AsioOutput::setBufferSize(settings->value("AsioBufferSamples", 0).toInt());
        synth->setAsioDevice(asio);
        // first start with this version: remember the names of what is used now. (Not after a
        // fall-back on another computer: the owner's own device name must stay for back home.)
        if (settings->value("SynthDefaultDeviceName").toString().isEmpty()) {
            BASS_DEVICEINFO i;
            if (BASS_GetDeviceInfo(DWORD(synth->defaultDevice()), &i))
                settings->setValue("SynthDefaultDeviceName", QString(i.name));
        }
        if (asio >= 0 && settings->value("AsioDeviceName").toString().isEmpty() && asio < AsioOutput::devices().count())
            settings->setValue("AsioDeviceName", AsioOutput::devices()[asio]);

        // audio quality
        {
            synth->setVoices(settings->value("SynthVoices", 500).toInt());
            synth->setSampleRate(44100);
            synth->setSincInterpolation(PerfMode::sinc(settings->value("SynthSinc", true).toBool()));   // smooth sample pitch (clear highs)
            synth->setReverbStrong(settings->value("ReverbStrong", false).toBool());
            synth->setClearSound(settings->value("ClearSound", 1).toInt());   // owner's pick 2026-12-05: light
        }

        // floating and fx
        bool useFloat = true;    // fixed: 32-bit floating point
        bool useFX = false;      // fixed: the old global reverb / chorus switch stays off
        synth->setUsetFloattingPoint(useFloat);
        synth->setUseFXRC(useFX);
        // the saved mastering (PRO) and the safety limiter (everyone): it was never applied at start-up
        MasteringDialog::applySaved(synth);


        // Soundfonts and Soundfonts map
        // move to setup in main function (main.cpp)

        // Synth EQ -> move to SynthMixer
        // Synth chorus -> move to SynthMixer
        // Synth reverb -> move to SynthMixer

        // Create synth mixer
        uiLog("start-up: main window: synth set");
        synthMix = new SynthMixerDialog(nullptr, this);
        uiLog("start-up: main window: mixer made");
    }


    // the karaoke maker's name at the start of songs shown as PTHK KARAOKE (Widgets/LyricsWidget.cpp)
    LyricsWidget::brandText() = settings->value("Lyrics/BrandOn", true).toBool()
        ? settings->value("Lyrics/BrandText", "PTHK KARAOKE").toString() : QString();

    { // Lyrics
        QString family  = settings->value("LyricsFamily", font().family()).toString();
        int size        = settings->value("LyricsSize", 40).toInt();
        int weight      = settings->value("LyricsWeight", 75).toInt();
        bool italic     = settings->value("LyricsItalic", false).toBool();
        bool strikeOut  = settings->value("LyricsStrikeOut", false).toBool();
        bool underline  = settings->value("LyricsUnderline", false).toBool();

        QString tColor  = settings->value("LyricsTextColor", "#f3f378").toString();
        QString tbColor = settings->value("LyricsTextBorderColor", "#000000").toString();
        QString toColor = settings->value("LyricsTextBorderOutColor", "#000000").toString();
        int     tbWidth = settings->value("LyricsTextBorderWidth", 3).toInt();
        int     toWidth = settings->value("LyricsTextBorderOutWidth", 2).toInt();

        QString cColor  = settings->value("LyricsCurColor", "#0000ff").toString();
        QString cbColor = settings->value("LyricsCurBorderColor", "#ffffff").toString();
        QString coColor = settings->value("LyricsCurBorderOutColor", "#000000").toString();
        int     cbWidth = settings->value("LyricsCurBorderWidth", 4).toInt();
        int     coWidth = settings->value("LyricsCurBorderOutWidth", 2).toInt();

        int     line1X  = settings->value("LyricsLine1X", 0).toInt();
        int     line2X  = settings->value("LyricsLine2X", 0).toInt();
        int     line1Y  = settings->value("LyricsLine1Y", 320).toInt();
        int     line2Y  = settings->value("LyricsLine2Y", 170).toInt();
        int     aTime   = settings->value("LyricsAnimationTime", 250).toInt();
        bool   autosize = settings->value("LyricsAutoFontSize", true).toBool();

        QFont f;
        f.setFamily(family);
        f.setPointSize(size);
        f.setWeight(weight);
        f.setItalic(italic);
        f.setStrikeOut(strikeOut);
        f.setUnderline(underline);

        lyrWidget->setTextFont(f);
        lyrWidget->setTextColor(QColor(tColor));
        lyrWidget->setTextBorderColor(QColor(tbColor));
        lyrWidget->setTextBorderOutColor(QColor(toColor));
        lyrWidget->setTextBorderWidth(tbWidth);
        lyrWidget->setTextBorderOutWidth(toWidth);

        lyrWidget->setCurColor(QColor(cColor));
        lyrWidget->setCurBorderColor(QColor(cbColor));
        lyrWidget->setCurBorderOutColor(QColor(coColor));
        lyrWidget->setCurBorderWidth(cbWidth);
        lyrWidget->setCurBorderOutWidth(coWidth);

        lyrWidget->setLine1Position(static_cast<LinePosition>(line1X));
        lyrWidget->setLine2Position(static_cast<LinePosition>(line2X));
        lyrWidget->setLine1Y(line1Y);
        lyrWidget->setLine2Y(line2Y);
        lyrWidget->setAnimationTime(aTime);
        lyrWidget->setAutoFontSize(autosize);
    }


    { // Video and MP3 songs (both played by videoPlayer); default folders under Music (writable,
      // unlike the program folder in Program Files) so "Add songs" can copy files there
        QString songs = QStandardPaths::writableLocation(QStandardPaths::MusicLocation) + "/PTHK Karaoke Songs";
        const QString defVideo = (Config::isPortableMode() || !qApp->applicationDirPath().contains("Program Files", Qt::CaseInsensitive)) ? (QDir::fromNativeSeparators(qApp->applicationDirPath()) + "/Songs/VIDEO") : (songs + "/VIDEO");
        const QString vPath = Config::relocatePath(settings->value("VideoPath", defVideo).toString());
        settings->setValue("VideoPath", vPath);
        db->setVideoPath(vPath);
        const QString defMp3 = (Config::isPortableMode() || !qApp->applicationDirPath().contains("Program Files", Qt::CaseInsensitive)) ? (QDir::fromNativeSeparators(qApp->applicationDirPath()) + "/Songs/MP3") : (songs + "/MP3");
        const QString mPath = Config::relocatePath(settings->value("MP3Path", defMp3).toString());
        settings->setValue("MP3Path", mPath);
        db->setMp3Path(mPath);
        setAcceptDrops(true);

        videoPlayer = new QMediaPlayer(this);
        videoPlayer->setVideoOutput(videoWidget->videoSurface());

        connect(videoPlayer, &QMediaPlayer::durationChanged, this, [this](qint64 d) {
            if (!videoActive)
                return;
            ui->sliderPosition->setMaximum(int(d));
            onPlayerDurationMSChanged(d);
        });
        connect(videoPlayer, &QMediaPlayer::positionChanged, this, [this](qint64 p) {
            if (!videoActive)
                return;
            videoWidget->frameSurface()->setClock(p);
            if (aiStems) {
                // the picture comes first: behind the sound for over a second while playing -> the
                // AI stops for this song. A moment behind (a song starting part way in shows its
                // first frame, then jumps) is not counted.
                const qint64 shownMs = videoWidget->shownTimeUs() / 1000;
                const qint64 behind = shownMs >= 0 ? p - shownMs : 0;
                static QElapsedTimer lagging;
                if (behind > 120 && behind < 5000 && videoPlayer->state() == QMediaPlayer::PlayingState) {
                    if (!lagging.isValid())
                        lagging.start();
                    else if (lagging.elapsed() > 1000)
                        aiStems->yieldToVideo();
                } else {
                    lagging.invalidate();
                }
            }
            if (videoAudioTempo) {
                DWORD flags = BASS_Mixer_ChannelFlags(videoAudioTempo, 0, 0);
                if (flags & BASS_MIXER_CHAN_PAUSE) {
                    if (videoPlayer->state() == QMediaPlayer::PlayingState) {
                        BASS_Mixer_ChannelSetPosition(videoAudioTempo,
                            BASS_ChannelSeconds2Bytes(videoAudioTempo, p / 1000.0), BASS_POS_BYTE);
                        BASS_Mixer_ChannelFlags(videoAudioTempo, 0, BASS_MIXER_CHAN_PAUSE);
                    }
                } else if (p > 500) {
                    const qint64 aPos = videoAudioPositionMs();
                    if (std::abs(p - aPos) > 250) {
                        BASS_Mixer_ChannelSetPosition(videoAudioTempo,
                            BASS_ChannelSeconds2Bytes(videoAudioTempo, p / 1000.0), BASS_POS_BYTE);
                    }
                }
                // vocal cut on: the AI separates from the play position on (see AiStems.h)
                if (aiStems && aiPrepareVideo() && !videoStemMixer->stems()->complete.load())
                    aiStems->setFocus(videoAudioFile, p / 1000.0);
                if (videoStemMixer && timingLogsOn()) {    // diagnostics: the stems follow the sound
                    static QElapsedTimer every;
                    if (!every.isValid() || every.elapsed() > 2000) {
                        every.restart();
                        BASS_CHANNELINFO ci;
                        const double rate = BASS_ChannelGetInfo(videoAudioStream, &ci) && ci.freq ? ci.freq : 44100.0;
                        const qint64 shown = videoWidget->shownTimeUs();
                        uiLog(QString("video %1 ms, sound %2 ms, stems reader %3 ms, AI heard %4 | picture on screen %5 ms"
                                      " (behind %6 ms), frames shown %7 dropped %8 | cut %9")
                              .arg(p).arg(videoAudioPositionMs()).arg(qint64(videoStemMixer->position() * 1000.0 / rate))
                              .arg(videoStemMixer->aiHeard() ? "yes" : "no")
                              .arg(shown / 1000).arg(shown >= 0 ? p - shown / 1000 : -1)
                              .arg(videoWidget->takeShown()).arg(videoWidget->takeDropped())
                              .arg(ui->chMix->isMuteVoice() ? "on" : "off")
                              + QString(", late frames skipped %1").arg(videoWidget->takeSkippedLate()));
                    }
                }
            }
            if (!ui->sliderPosition->isSliderDown())
                ui->sliderPosition->setValue(int(p));
            onPlayerPositionMSChanged(p);
            if (mediaIsAudio) {     // MP3 + LRC: the lyric cursors are in milliseconds
                lyrWidget->setPositionCursor(int(p));
                checkEndAfterLyrics(p, videoPlayer->duration() - p);
            }
        });
        videoPlayer->setNotifyInterval(40);

        // MP3 through the main mixer (BASS): position, lyrics and end of song
        mp3Timer = new QTimer(this);
        mp3Timer->setInterval(40);
        connect(mp3Timer, &QTimer::timeout, this, [this]() {
            if (!mp3Stream)
                return;
            const qint64 p = mp3PositionMs();
            if (!ui->sliderPosition->isSliderDown())
                ui->sliderPosition->setValue(int(p));
            onPlayerPositionMSChanged(p);
            lyrWidget->setPositionCursor(int(p));
            if (BASS_ChannelIsActive(mp3Stream) == BASS_ACTIVE_STOPPED) {      // decoded to the end
                mp3Timer->stop();
                QTimer::singleShot(0, this, [this]() { songFinished(); });
            } else {
                QWORD len = BASS_ChannelGetLength(mp3Stream, BASS_POS_BYTE);
                checkEndAfterLyrics(p, qint64(BASS_ChannelBytes2Seconds(mp3Stream, len) * 1000) - p);
            }
        });
        connect(videoPlayer, &QMediaPlayer::mediaStatusChanged, this, [this](QMediaPlayer::MediaStatus s) {
            if (videoActive && s == QMediaPlayer::EndOfMedia)
                songFinished();
        });
        connect(videoPlayer, QOverload<QMediaPlayer::Error>::of(&QMediaPlayer::error), this, [this](QMediaPlayer::Error) {
            if (!videoActive)
                return;
            QString err = videoPlayer->errorString();
            if (err.isEmpty())
                err = tr("ไฟล์เสียหาย หรือ Windows ไม่มีตัวถอดรหัสสำหรับไฟล์นี้");
            stop();
            QMessageBox::warning(this, tr("ไม่สามารถเล่นวิดีโอได้"), err);
        });
    }


    { // song transitions: fade timer
        loadTransitionSettings();
        fadeTimer = new QTimer(this);
        fadeTimer->setInterval(40);
        connect(fadeTimer, &QTimer::timeout, this, [this]() {
            const double t = fadeMs > 0 ? qMin(1.0, fadeClock.elapsed() / double(fadeMs)) : 1.0;
            fadeGain = fadeFrom + (fadeTo - fadeFrom) * t;
            applyVolume();
            if (t >= 1.0) {
                fadeTimer->stop();
                std::function<void()> done = fadeDone;
                fadeDone = nullptr;
                if (done)
                    done();
            }
        });
    }


    { // DMX stage lights
        dmxLights = new DmxLights(this);
        dmxLights->configure(DmxLights::Mode(settings->value("DmxMode", 0).toInt()),
                             settings->value("DmxPort", "").toString(),
                             settings->value("DmxStartChannel", 1).toInt(),
                             settings->value("DmxFixtures", 4).toInt());
    }


    { // Vocal score: compare the microphone pitch with the vocal melody (MIDI channel 9) every 50 ms
        scoreLabel = new QLabel(this);
        scoreLabel->setAlignment(Qt::AlignCenter);
        scoreLabel->setStyleSheet("QLabel { color: #ffe066; background-color: rgba(0, 0, 0, 170);"
                                  " border-radius: 24px; padding: 24px 48px; }");
        QFont sf = scoreLabel->font();
        sf.setPointSize(48);
        sf.setBold(true);
        scoreLabel->setFont(sf);
        scoreLabel->hide();

        scoreTimer = new QTimer(this);
        scoreTimer->setInterval(50);
        connect(scoreTimer, &QTimer::timeout, this, [this]() {
            if (melodyNote < 0)
                return;
            scoreFrames++;
            const float hz = MicInput::get().pitchHz();
            if (hz <= 0.0f)
                return;
            const double sung = 69.0 + 12.0 * std::log2(hz / 440.0);
            double d = std::fmod(std::fabs(sung - melodyNote), 12.0);     // octave does not matter
            d = qMin(d, 12.0 - d);
            if (d <= 1.0)
                scoreHits++;
        });

        connect(player, &MidiPlayer::sendedEvent, this, [this](MidiEvent e) {
            if (e.channel() == 9 && e.eventType() == MidiEventType::NoteOn && e.data2() > 0) {
                if (MidiPlayer::isKickNumber(e.data1()))
                    dmxLights->kick();
                else if (MidiPlayer::isSnareNumber(e.data1()))
                    dmxLights->snare();
                return;
            }
            if (e.channel() != 8)
                return;
            const int note = e.data1() + player->transpose();
            if (e.eventType() == MidiEventType::NoteOn && e.data2() > 0)
                melodyNote = note;
            else if ((e.eventType() == MidiEventType::NoteOff || e.eventType() == MidiEventType::NoteOn)
                     && note == melodyNote)
                melodyNote = -1;
        });

        setVocalScore(settings->value("VocalScore", false).toBool());
    }


    { // Init UI
        this->setWindowTitle("PTHK Karaoke  " + QApplication::applicationVersion());

        Utils::LAST_OPEN_DIR = settings->value("LastOpenDir", QDir::homePath()).toString();

        updateDetail->hide();
        updateDetail->resize(250, 60);
        updateDetail->setText("กำลังปรับปรุงฐานข้อมูล");

        ui->detail->hide();
        ui->frameSearch->hide();
        ui->playlistWidget->hide();
        ui->songDetail->hide();
        ui->songMedley->hide();
        ui->sliderVolume->setValue(player->volume());

        // 249
        ui->playlistWidget->setMinimumHeight(305);
        ui->playlistWidget->setMaximumHeight(305);

        { // Playback control
            ui->btnPlay->setIconFiles(":/Icons/play-white", ":/Icons/play-blue");
            ui->btnPause->setIconFiles(":/Icons/pause-white", ":/Icons/pause-blue");
            ui->btnStop->setIconFiles(":/Icons/stop-white", ":/Icons/stop-blue");
            ui->btnPrevious->setIconFiles(":/Icons/previous-white", ":/Icons/previous-blue");
            ui->btnNext->setIconFiles(":/Icons/next-white", ":/Icons/next-blue");

            ui->btnVolumeMute->setIconFiles(":/Icons/volume-white", ":/Icons/volume-blue");
        }

        #ifdef __linux__
        { // UI Font in linux
            QString fontName = "TH Sarabun New Bold";
            QFont f = ui->lbSearch->font();
            f.setBold(true);
            f.setFamily(fontName);
            f.setPointSize(f.pointSize() - 12);

            ui->lbSearch->setFont(f);
            ui->lbArtist->setFont(f);
            ui->lbBtw->setFont(f);
            ui->lbId->setFont(f);
            ui->lbName->setFont(f);
            ui->lbTempoKey->setFont(f);
            ui->lbType->setFont(f);

            f.setPointSize(f.pointSize() - 4);
            ui->lbLyrics->setFont(f);
        }
        #endif

        connect(db, SIGNAL(started()), updateDetail, SLOT(show()));
        connect(db, SIGNAL(finished()), updateDetail, SLOT(hide()));
        connect(db, SIGNAL(updatePositionChanged(int)), this, SLOT(onDbUpdateChanged(int)));

        connect(timer1, SIGNAL(timeout()), this, SLOT(showCurrentTime()));
        connect(timer2, SIGNAL(timeout()), this, SLOT(hideUIFrame()));

        // SIB songs imported from the collection index have no lyrics preview / real tempo:
        // fill them in from the .sib files in the background (see SibBackfill.h).
        QTimer::singleShot(15000, this, [this]() { startSibBackfill(); });
        // downloaded clips whose AI vocal separation was not finished: go on (see AiStems.h)
        QTimer::singleShot(20000, this, [this]() { resumeAiStems(); });
        applyCornerDisplay();
        styleSearchBar();
        // the queue: a click keeps it open, a double-click plays that song (like Enter)
        connect(ui->playlistWidget, &PlaylistWidget::rowClicked, this, [this](int) {
            timer2->start(playlist_timeout);
        });
        connect(ui->playlistWidget, &PlaylistWidget::rowDoubleClicked, this, [this](int row) {
            if (row < 0 || row >= playlist.size())
                return;
            if (isShopStrictLocked() && isSongPlaying() && !idlePlaying) {
                notifyShopStrictLocked(tr("ข้ามไปเล่นเพลงในคิว"));
                return;
            }
            ui->playlistWidget->hide();
            play(row);
            setFocus();
        });
        connect(ui->playlistWidget, &PlaylistWidget::queueKeyRequested, this, [this](int key) {
            QKeyEvent event(QEvent::KeyPress, key, Qt::NoModifier);
            keyPressEvent(&event);
            setFocus();
        });
        {   // automatic update check (settings: Update/Auto, Update/IntervalHours)
            QTimer *upd = new QTimer(this);
            upd->setInterval(30 * 60 * 1000);
            auto due = [this]() {
                if (!settings->value("Update/Auto", true).toBool())
                    return;
                const int hours = qBound(1, settings->value("Update/IntervalHours", 24).toInt(), 24 * 30);
                const QDateTime last = settings->value("Update/LastCheck").toDateTime();
                if (!last.isValid() || last.secsTo(QDateTime::currentDateTime()) >= qint64(hours) * 3600
                        || last > QDateTime::currentDateTime())
                    checkForUpdate(false);
            };
            connect(upd, &QTimer::timeout, this, due);
            upd->start();
            QTimer::singleShot(20000, this, due);
        }
        connect(db, &SongDatabase::finished, this, [this]() {
            startSibBackfill();
            db->startFuzzyIndex();
            QTimer::singleShot(30000, this, [this]() { startLyricsIndex(); });     // new songs into the lyrics index
        });
        // full lyrics for "ค้นจากเนื้อร้อง" (see LyricsIndex.h): new songs only, after the start is over
        QTimer::singleShot(60000, this, [this]() { startLyricsIndex(); });
        QTimer::singleShot(3000, this, [this]() { db->startFuzzyIndex(); });   // approximate search
        QTimer::singleShot(2500, this, [this]() { showFirstRunGuide(); });     // no songs yet: where to start

        // Audio songs (YouTube / video / MP3) on the synth mixer: band levels (see AudioBandMeter.h)
        {
            audioMeter = new AudioBandMeter();
            audioMeter->setEqBypass(settings->value("AudioSoundMode", 1).toInt() != 2);
            audioMeter->setClear(settings->value("AudioClear", true).toBool());   // "เสียงใส"
            if (synthMix)
                synthMix->setAudioEq(audioMeter);       // the audio song faders drive its EQ
            QTimer *meterTimer = new QTimer(this);
            meterTimer->setInterval(40);
            connect(meterTimer, &QTimer::timeout, this, [this]() {
                static int idleTicks = 0;
                DWORD h = 0;
#ifdef KM_HAVE_PROCLOOP
                if (ytActive && ytAudio && ytAudio->running())
                    h = ytAudio->outputHandle();
#endif
                if (!h && videoActive && videoAudioTempo)
                    h = videoAudioTempo;
                if (!h && mp3Stream)
                    h = mp3Stream;
                audioMeter->attach(h);
                // the mixer shows the audio song faders while one plays (back to MIDI ~1 s after it ends,
                // so a short gap while YouTube buffers does not flip them)
                idleTicks = h ? 0 : idleTicks + 1;
                if (synthMix && (h || idleTicks > 25))
                    synthMix->setAudioMode(h != 0);
                if (!h || !synthMix || !synthMix->isVisible())
                    return;
                const int total = audioMeter->totalLevel();     // first: the strips compare with it
                int lv[AudioBandMeter::kStrips];
                for (int s = 0; s < AudioBandMeter::kStrips; ++s)
                    lv[s] = audioMeter->stripLevel(s);
                synthMix->showAudioStrips(lv, AudioBandMeter::kStrips, total);
            });
            meterTimer->start();
        }

        // Drum hold messages (see MidiSequencer::toggleDrumHold)
        connect(player, &MidiPlayer::drumHoldChanged, this, [this](int st) {
            showDrumHoldBanner(st);
            switch (st) {
            case 1:
                ui->detail->setDetail(tr("ค้างจังหวะกลอง"), tr("ดนตรีจะหยุดในจังหวะถัดไป เหลือแต่กลอง"));
                detailTimer->start(4000);
                break;
            case 2:
                ui->detail->setDetail(tr("ค้างจังหวะกลองอยู่"), tr("กด Ctrl+D (หรือ Pause) อีกครั้ง = ลูกส่งแล้วเข้าเพลงต่อ"));
                detailTimer->stop();        // stays until released
                break;
            case 3:
                ui->detail->setDetail(tr("ลูกส่ง"), tr("เข้าเพลงต่อในห้องถัดไป"));
                detailTimer->start(4000);
                break;
            default:
                detailTimer->start(800);
                return;
            }
            ui->detail->show();
        });

        // UI watchdog: logs when the window stops responding for > 120 ms (ui-timing.log)
        {
            QTimer *watch = new QTimer(this);
            watch->setInterval(50);
            QElapsedTimer *last = new QElapsedTimer();
            last->start();
            connect(watch, &QTimer::timeout, this, [this, last]() {
                const qint64 gap = last->restart();
                if (gap > 120) {
                    QStringList what;
                    if (ui->frameSearch->isVisible()) what << "search open";
                    if (ui->playlistWidget->isVisible()) what << "queue open";
                    if (player->isPlayerPlaying()) what << "MIDI playing";
                    if (ytActive) what << "YouTube";
                    if (videoActive) what << "video";
                    if (synthMix && synthMix->isVisible()) what << "mixer open";
                    uiLog(QString("UI stall %1 ms [%2]").arg(gap).arg(what.join(", ")));
                }
            });
            watch->start();
        }

        // Mouse at the top edge of the screen: show the playing song's details (code, name,
        // artist, key, tempo, file type). Polled, because the player doesn't track the mouse.
        {
            QTimer *hoverTimer = new QTimer(this);
            hoverTimer->setInterval(200);
            connect(hoverTimer, &QTimer::timeout, this, [this]() {
                if (!isActiveWindow() || playingSong.id().isEmpty())
                    return;
                const QPoint p = mapFromGlobal(QCursor::pos());
                const bool atTop = p.x() >= 0 && p.x() < width() && p.y() >= 0 && p.y() < qMax(40, height() / 12);
                if (!atTop)
                    return;
                if (ui->frameSearch->isVisible() || ui->playlistWidget->isVisible() || ui->chMix->isVisible())
                    return;     // don't cover what the user opened
                if (!ui->songDetail->isVisible()) {
                    ui->songDetail->setDetail(&playingSong);
                    ui->songDetail->adjustSize();
                    showSongDetail();
                }
                timer2->start(songDetail_timeout);   // stays while the mouse is up there
            });
            hoverTimer->start();
        }

        connect(positionTimer, SIGNAL(timeout()), this, SLOT(onPositiomTimerTimeOut()));
        connect(lyricsTimer, SIGNAL(timeout()), this, SLOT(onLyricsTimerTimeOut()));

        connect(detailTimer, SIGNAL(timeout()), this, SLOT(onDetailTimerTimeout()));

        connect(ui->btnPause, SIGNAL(clicked()), this, SLOT(pause()));
        connect(ui->btnStop, SIGNAL(clicked()), this, SLOT(stop()));
        connect(ui->btnNext, SIGNAL(clicked()), this, SLOT(playNext()));
        connect(ui->btnPrevious, SIGNAL(clicked()), this, SLOT(playPrevious()));
        connect(ui->sliderPosition, SIGNAL(sliderPressed()), this, SLOT(onSliderPositionPressed()));
        connect(ui->sliderPosition, SIGNAL(sliderReleased()), this, SLOT(onSliderPositionReleased()));
        ui->sliderPosition->installEventFilter(this);
        connect(ui->sliderPosition, &QSlider::sliderMoved, this, [this](int val) {
            static QElapsedTimer dragTimer;
            const bool throttle = dragTimer.isValid() && dragTimer.elapsed() < 90;
            if (mp3Stream) {
                onPlayerPositionMSChanged(val);
                lyrWidget->setSeekPositionCursor(val);
                if (!throttle) {
                    dragTimer.start();
                    BASS_Mixer_ChannelSetPosition(mp3Stream, BASS_ChannelSeconds2Bytes(mp3Stream, val / 1000.0), BASS_POS_BYTE);
                }
                return;
            }
            if (videoActive) {
                onPlayerPositionMSChanged(val);
                if (mediaIsAudio)
                    lyrWidget->setSeekPositionCursor(val);
                if (!throttle) {
                    dragTimer.start();
                    videoPlayer->setPosition(val);
                    if (videoAudioTempo)
                        BASS_Mixer_ChannelSetPosition(videoAudioTempo, BASS_ChannelSeconds2Bytes(videoAudioTempo, val / 1000.0), BASS_POS_BYTE);
                }
                return;
            }
#ifdef PTHK_WEBENGINE
            if (ytActive) {
                onPlayerPositionMSChanged(val);
                if (!throttle) {
                    dragTimer.start();
                    ytPlayer->seek(val, true);
#ifdef KM_HAVE_PROCLOOP
                    delayedFrames.clear();
#endif
                }
                return;
            }
#endif
            if (player->midiSequencer() && player->midiSequencer()->midiFile() && !player->midiSequencer()->midiFile()->events().isEmpty()) {
                lyrWidget->setSeekPositionCursor(val);
                if (secondLyr != nullptr)
                    secondLyr->setSeekPositionCursor(val);
                const qint64 ms = qint64(player->midiSequencer()->midiFile()->timeFromTick(val, player->midiSequencer()->bpmSpeed()) * 1000);
                onPlayerPositionMSChanged(ms);
                ui->rhmWidget->setCurrentBeat(player->midiSequencer()->midiFile()->beatFromTick(val));
            }
        });
        connect(ui->sliderVolume, SIGNAL(valueChanged(int)), this, SLOT(onSliderVolumeValueChanged(int)));

        timer1->start(1000);

        uiLog("start-up: main window: before the playback bar");
        { // Playback bar (see BarButton.h): the song, its position, and three groups of buttons:
          // playing, karaoke tools, songs and the program. Each button does what its key does.
            QFrame *bar = ui->frameControl;
            const double s = BarButton::scale();
            // the ui's transport buttons are replaced by bar buttons; its layouts by the ones below
            for (QWidget *w : std::initializer_list<QWidget *>{ ui->btnPlay, ui->btnPause, ui->btnStop, ui->btnPrevious, ui->btnNext })
                w->hide();
            ui->label_4->hide();
            delete bar->layout();               // its nested layouts go too; the widgets stay

            auto mk = [this, bar](const QString &label, const char *icon, const QString &tip) {
                BarButton *b = new BarButton(label, BarIcons::byName(icon), bar, BarIcons::colorOf(QString::fromLatin1(icon)));
                b->setToolTip(tip);
                return b;
            };
            auto sep = [bar, s]() {
                QFrame *f = new QFrame(bar);
                f->setFixedWidth(1);
                f->setMinimumHeight(int(36 * s));
                f->setStyleSheet("background-color: rgba(255, 255, 255, 38); border: none;");
                return f;
            };

            // song line
            barTitle = new QLabel(bar);
            barMeta = new QLabel(bar);
            barTitle->setStyleSheet("color: #f5f6fa; background: transparent;");
            barMeta->setStyleSheet("color: #aab0bd; background: transparent;");
            {
                QFont f = barTitle->font();
                f.setPointSizeF(10.5 * s);
                f.setBold(true);
                barTitle->setFont(f);
                f.setBold(false);
                f.setPointSizeF(9.5 * s);
                barMeta->setFont(f);
            }
            barTitle->setTextFormat(Qt::PlainText);
            barTitle->setMinimumWidth(80);
            barTitle->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

            // playing
            BarButton *prev = mk(tr("ก่อนหน้า"), "prev", tr("เพลงก่อนหน้า (F8)"));
            connect(prev, &QAbstractButton::clicked, this, [this]() {
                if (isShopStrictLocked()) { notifyShopStrictLocked(tr("เพลงก่อนหน้า")); return; }
                playPrevious();
            });
            btnPlayPause = mk(tr("เล่น"), "play", tr("เล่น / พัก (F5 / F6)"));
            btnPlayPause->setBig(true);
            connect(btnPlayPause, &QAbstractButton::clicked, this, [this]() {
                if (isShopStrictLocked()) { notifyShopStrictLocked(tr("เล่น / พักเพลง")); return; }
                if (songIsRunning())
                    pause();
                else
                    on_btnPlay_clicked();
                updateBarStatus();
            });
            BarButton *stopBtn = mk(tr("หยุด"), "stop", tr("หยุด (F7)"));
            connect(stopBtn, &QAbstractButton::clicked, this, [this]() {
                if (isShopStrictLocked()) { notifyShopStrictLocked(tr("หยุดเพลง")); return; }
                stop();
            });
            BarButton *nextBtn = mk(tr("ถัดไป"), "next", tr("เพลงถัดไป (F9)"));
            connect(nextBtn, &QAbstractButton::clicked, this, [this]() {
                if (isShopStrictLocked()) { notifyShopStrictLocked(tr("ข้ามไปเพลงถัดไป")); return; }
                playNext();
            });
            BarButton *end = mk(tr("จบเพลง"), "end", tr("จบเพลงนี้แบบค่อย ๆ เบาลง แล้วไปเพลงถัดไป (End)"));
            connect(end, &QAbstractButton::clicked, this, [this]() {
                if (isShopStrictLocked()) { notifyShopStrictLocked(tr("จบเพลง")); return; }
                endSongSmoothly();
            });
            BarButton *restartBtn = mk(tr("เริ่มใหม่"), "restart", tr("เล่นเพลงนี้ใหม่ตั้งแต่ต้น (Home)"));
            connect(restartBtn, &QAbstractButton::clicked, this, [this]() {
                if (isShopStrictLocked()) { notifyShopStrictLocked(tr("เริ่มเพลงใหม่")); return; }
                if (playingSong.id() != "")
                    play(-1);
            });

            // karaoke tools
            btnMuteVocal = mk(tr("ตัดเสียงร้อง"), "mic", tr("ปิด / เปิด เสียงร้องนำ (*)\n"
                                                         "ลูกศรด้านขวา: ปรับระดับเสียงร้อง / ดนตรี ตอนตัด"));
            btnMuteVocal->setCheckable(true);
            btnMuteVocal->setArrow([this]() { showVocalLevelPopup(btnMuteVocal); });
            connect(btnMuteVocal, &QAbstractButton::toggled, this, [this](bool on) {
                if (ui->chMix->isMuteVoice() != on)
                    ui->chMix->setMuteVoice(on);
                on = ui->chMix->isMuteVoice();      // (idle music: a press may have turned it on instead)
#ifdef KM_HAVE_PROCLOOP
                applyYtVocalCut();
#endif
                applyVideoVocalCut();
                updateCutButton();
                if (on && cutWaiting) {
                    ui->detail->setDetail(tr("รอตัดเสียงร้องด้วย AI"), tr("พร้อมแล้วจะตัดให้เอง (ดูวงรอบปุ่ม)"));
                    ui->detail->show();
                    detailTimer->start(3000);
                    return;
                }
                ui->detail->setDetail(tr("เสียงร้อง "), on ? tr("ปิด") : tr("เปิด"));
                ui->detail->show();
                detailTimer->start(3000);
            });
            connect(ui->chMix, &ChannelMixer::muteVoiceChanged, this, [this](bool on) {
                // Idle music keeps its singer whatever the cut button says (IdleMusic/KeepVocal). A press
                // during it means the operator wants the cut now: the button rules from here. If the cut
                // was already "on" (from the last customer song), this press turned it off although the
                // singer was heard all along: it means "cut", so it goes back on.
                if (keepIdleVocal()) {
                    idleVocalByUser = true;
                    if (!on) {
                        ui->chMix->setMuteVoice(true);  // (comes back here with on = true)
                        return;
                    }
                }
                if (btnMuteVocal && btnMuteVocal->isChecked() != on) {
                    QSignalBlocker block(btnMuteVocal);
                    btnMuteVocal->setChecked(on);
                }
#ifdef KM_HAVE_PROCLOOP
                applyYtVocalCut();
#endif
                applyVideoVocalCut();
                updateCutButton();
            });

            keyControl = new KeyControl(bar);
            keyControl->onStep = [this](int step) { changeSongKey(step); updateBarStatus(); };
            tempoControl = new KeyControl(bar, tr("ความเร็ว"), BarIcons::tempo,
                tr("ความเร็วเพลง: ซ้าย = ช้าลง (Page Down), ขวา = เร็วขึ้น (Page Up) - เพลง MIDI"));
            tempoControl->onStep = [this](int step) { changeSongTempo(step); updateBarStatus(); };

            btnMedley = mk(tr("เมดเลย์"), "medley", tr("เปิด / ปิด โหมดเมดเลย์ ต่อเพลงเนียนตามจังหวะ (F4)\n"
                                                        "ลูกศรด้านขวา: ตั้งค่าเมดเลย์"));
            btnMedley->setCheckable(true);
            connect(btnMedley, &QAbstractButton::clicked, this, [this]() {
                QKeyEvent ev(QEvent::KeyPress, Qt::Key_F4, Qt::NoModifier);
                keyPressEvent(&ev);
                QSignalBlocker b(btnMedley);
                btnMedley->setChecked(player->isUseMedley());
            });
            btnMedley->setArrow([this]() { openMedleySettings(); });

            BarButton *fxBtn = mk(tr("เอฟเฟกต์"), "fx",
                tr("เสียงพิธีการ / เอฟเฟกต์ (ปรบมือ โห่ ฮา แคน พิณ เพลงชาติ เชิญประธาน ...)\n"
                   "คลิก = เปิดหน้าต่างเสียงทั้งหมด  ·  ลูกศรขวา = เมนูลัดเลือกกดเล่นเสียงได้ทันที"));
            connect(fxBtn, &QAbstractButton::clicked, this, [this]() {
                QTimer::singleShot(0, this, [this]() { openEventSounds(); });
            });
            fxBtn->setArrow([this, fxBtn]() {
                showEventSoundsQuickMenu(fxBtn->mapToGlobal(QPoint(0, 0)));
            });

            // drum hold (MIDI songs): click = the band stops at the next bar, drums keep the beat;
            // click again = drum fill, then the song carries on (same as Ctrl+D / Pause)
            btnDrumHold = mk(tr("ค้างกลอง"), "drum",
                tr("ค้างจังหวะกลอง: ดนตรีหยุดในจังหวะถัดไป เหลือกลองตีรอ (เนื้อร้องรอด้วย)\n"
                   "กดอีกครั้ง = ลูกส่ง แล้วเข้าเพลงต่อพอดีจังหวะ (Ctrl+D) - เพลง MIDI"));
            btnDrumHold->setCheckable(true);
            connect(btnDrumHold, &QAbstractButton::clicked, this, [this]() {
                toggleDrumHold();
                QSignalBlocker b(btnDrumHold);
                btnDrumHold->setChecked(player->isDrumHoldOn());
            });
            connect(player, &MidiPlayer::drumHoldChanged, btnDrumHold, [this](int st) {
                static const char *labels[] = { "ค้างกลอง", "ค้างกลอง…", "ส่งเข้าเพลง", "ลูกส่ง…" };
                QSignalBlocker b(btnDrumHold);
                btnDrumHold->setText(QObject::tr(labels[qBound(0, st, 3)]));
                btnDrumHold->setChecked(st != 0);
                fitControlBar();
            });

            // songs and the program
            BarButton *searchBtn = mk(tr("ค้นหาเพลง"), "search",
                tr("ค้นหาเพลง: พิมพ์รหัส ชื่อเพลง ศิลปิน หรือท่อนเนื้อร้อง (พิมพ์บนแป้นได้เลยตลอดเวลา)\n"
                   "คลิกเพลงในรายการเพื่อเลือก คลิกซ้ำ = เพิ่มเข้าคิว"));
            connect(searchBtn, &QAbstractButton::clicked, this, [this]() { openSearchBox(); });
            btnQueue = mk(tr("คิวเพลง (0)"), "queue", tr("ดูคิวเพลง เล่นตอนนี้ เลื่อนลำดับ หรือเอาออกจากคิว"));
            connect(btnQueue, &QAbstractButton::clicked, this, [this]() {
                if (ui->playlistWidget->isVisible()) {
                    hideUIFrame();
                } else {
                    showPlaylist();
                    if (ui->playlistWidget->currentRow() < 0)
                        ui->playlistWidget->setCurrentRow(0);
                    timer2->start(playlist_timeout);
                }
                setFocus();
            });
            BarButton *lists = mk(tr("เพลงโปรด"), "songs", tr("เพลงโปรด / เล่นล่าสุด / เพลงฮิต (F3)"));
            connect(lists, &QAbstractButton::clicked, this, [this]() {
                QKeyEvent ev(QEvent::KeyPress, Qt::Key_F3, Qt::NoModifier);
                keyPressEvent(&ev);
            });
            BarButton *yt = mk(tr("YouTube"), "youtube", tr("ค้นหาเพลงจาก YouTube แล้วเล่น หรือเพิ่มเข้าคิว (F10)"));
            connect(yt, &QAbstractButton::clicked, this, [this]() { showYouTubeSearch(); });
            BarButton *mixerBtn = mk(tr("มิกเซอร์"), "mixer", tr("เปิด / ปิด มิกเซอร์ปรับแต่งเสียงหลัก"));
            connect(mixerBtn, &QAbstractButton::clicked, this, [this]() {
                if (!requireShopUnlock(tr("มิกเซอร์ปรับแต่งเสียงหลัก")))
                    return;
                if (synthMix->isVisible() && !synthMix->isMinimized()) {
                    synthMix->hide();
                } else {
                    synthMix->showNormal();
                    synthMix->raise();
                    synthMix->activateWindow();
                }
            });

            BarButton *addSongBtn = mk(tr("เพิ่มเพลง"), "addSong",
                tr("เพิ่มเพลง NCN / วิดีโอ / MP3 / KAR เข้าคลังเพลงทันที เลือกทั้งโฟลเดอร์ได้ (ลากไฟล์หรือโฟลเดอร์มาวางบนจอก็ได้)"));
            connect(addSongBtn, &QAbstractButton::clicked, this, [this]() { showImportDialog(); });
            btnSecondScreen = mk(tr("จอที่ 2"), "screen2", tr("เปิด / ปิด หน้าจอเนื้อร้องบนจอที่สอง (คลิกขวาบนจอที่ 2 เพื่อปรับ)"));
            btnSecondScreen->setCheckable(true);
            connect(btnSecondScreen, &QAbstractButton::clicked, this, [this]() { showSecondMonitor(); });
            BarButton *fullBtn = mk(tr("เต็มจอ"), "fullscreen", tr("เต็มจอ / หน้าต่างปกติ (ดับเบิลคลิกบนจอก็ได้)"));
            connect(fullBtn, &QAbstractButton::clicked, this, [this]() { showFullScreenOrNormal(); });
            btnShopLock = mk(isShopLocked() ? tr("ล็อกอยู่") : tr("ล็อก"), "lock",
                             tr("ล็อก / ปลดล็อกหน้าจอสำหรับร้าน (Ctrl+L)\n"
                                "ลูกศรด้านขวา: ตั้งค่าล็อกหน้าจอ และเพลงคลอเมื่อคิวว่าง"));
            btnShopLock->setCheckable(true);
            btnShopLock->setChecked(isShopLocked());
            connect(btnShopLock, &QAbstractButton::clicked, this, [this]() { toggleShopLock(); });
            btnShopLock->setArrow([this]() { openShopModeSettings(); });
            btnSubtitles = mk(tr("ซับไตเติล"), "subtitles", tr("เปิด / ปิด ซับไตเติล YouTube (CC)"));
            btnSubtitles->setCheckable(true);
            btnSubtitles->setChecked(settings->value("YtShowSubtitles", false).toBool());
            connect(btnSubtitles, &QAbstractButton::toggled, this, [this](bool on) {
                settings->setValue("YtShowSubtitles", on);
#ifdef PTHK_WEBENGINE
                if (ytPlayer)
                    ytPlayer->setSubtitlesVisible(on);
#endif
                ui->detail->setDetail(tr("ซับไตเติล (CC) "), on ? tr("เปิด") : tr("ปิด"));
                ui->detail->show();
                detailTimer->start(3000);
            });
            btnBarMore = mk(tr("เมนู"), "more",
                tr("เสียงพิธีการ คลังเพลง เสียง จอ โหมดร้าน ตั้งค่าและช่วยเหลือ\n"
                   "คลิกขวา / ลูกศรขวา หรือ Ctrl+K = เปิดหน้าต่างคำสั่งทั้งหมด (ค้นหาทุกเมนู)"));
            connect(btnBarMore, &QAbstractButton::clicked, this, [this]() {
                showContextMenuAt(btnBarMore->mapToGlobal(QPoint(0, 0)));
            });
            btnBarMore->setArrow([this]() {
                QTimer::singleShot(0, this, [this]() { showCommandPalette(); });
            });

            // Order on the bar narrowing down: least-used buttons fold into the menu first when the window is narrow
            barButtons = { btnSubtitles, addSongBtn, lists, fullBtn, btnSecondScreen, btnShopLock, mixerBtn, prev, restartBtn, end, btnDrumHold, btnMedley, fxBtn, yt };
            for (QAbstractButton *b : std::initializer_list<QAbstractButton *>{ prev, restartBtn, end, btnDrumHold, btnMedley, btnSubtitles })
                b->setProperty("songTool", true);

            QVBoxLayout *v = new QVBoxLayout(bar);
            v->setContentsMargins(int(12 * s), int(5 * s), int(12 * s), int(5 * s));
            v->setSpacing(int(3 * s));
            QHBoxLayout *info = new QHBoxLayout();
            info->setSpacing(int(12 * s));
            info->addWidget(barTitle, 1);
            info->addWidget(barMeta);
            QHBoxLayout *seek = new QHBoxLayout();
            seek->setSpacing(int(10 * s));
            seek->addWidget(ui->lbPosition);
            seek->addWidget(ui->sliderPosition, 1);
            seek->addWidget(ui->lbDuration);
            QHBoxLayout *row = new QHBoxLayout();
            row->setSpacing(int(3 * s));
            for (QWidget *w : std::initializer_list<QWidget *>{ prev, btnPlayPause, stopBtn, nextBtn, restartBtn, end })
                row->addWidget(w);
            row->addSpacing(int(5 * s));
            row->addWidget(sep());
            row->addSpacing(int(5 * s));
            for (QWidget *w : std::initializer_list<QWidget *>{ btnMuteVocal, btnDrumHold, keyControl, tempoControl, btnMedley, fxBtn })
                row->addWidget(w);
            row->addStretch(1);
            for (QWidget *w : std::initializer_list<QWidget *>{ searchBtn, btnQueue, lists, yt, addSongBtn, btnSubtitles,
                                                                 mixerBtn, btnSecondScreen, fullBtn, btnShopLock, btnBarMore })
                row->addWidget(w);
            row->addSpacing(int(5 * s));
            row->addWidget(sep());
            row->addSpacing(int(5 * s));
            row->addWidget(ui->btnVolumeMute);
            row->addWidget(ui->sliderVolume);
            v->addLayout(info);
            v->addLayout(seek);
            v->addLayout(row);

            // the bar shows what is playing; the cut button whether the AI is ready (twice a second)
            QTimer *status = new QTimer(this);
            status->setInterval(500);
            connect(status, &QTimer::timeout, this, [this]() { updateBarStatus(); });
            status->start();
            updateBarStatus();

            ui->frameControl->installEventFilter(this);
            QTimer::singleShot(0, this, [this]() { fitControlBar(); });
        }

        // Every shortcut (Home, End, PageUp/Down, arrows, numbers...) is handled by this window.
        // A clicked slider or button used to keep the keyboard: End then moved the volume slider
        // to maximum instead of ending the song. Nothing in the player takes the focus any more.
        for (QWidget *child : findChildren<QWidget *>())
            child->setFocusPolicy(Qt::NoFocus);
        setFocusPolicy(Qt::StrongFocus);

        // ... and while the mixer window is the active one (even with a fader focused)
        qApp->installEventFilter(this);
    }


    QTimer::singleShot(0, this, [this]() { setupEdgePanel(); });

    // Keep the player's memory in RAM. The SoundFonts ("load all") and the drum VSTi keep their
    // samples in memory (~4 GB here); when the PC ran short of RAM, Windows moved parts of them to
    // the page file, and a MIDI song crackled while the sound thread waited to read them back.
    // A hard minimum working set (what the player uses now, at most 55% of the RAM) stops that.
    // Checked again every 20 s: SoundFonts and VSTs are loaded and changed at any time.
    {
        QTimer *keepRam = new QTimer(this);
        keepRam->setInterval(20000);
        auto apply = []() {
            static SIZE_T lastMin = 0;
            PROCESS_MEMORY_COUNTERS_EX pm = {};
            MEMORYSTATUSEX ms = {};
            ms.dwLength = sizeof(ms);
            if (!K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&pm, sizeof(pm))
                || !GlobalMemoryStatusEx(&ms))
                return;
            const SIZE_T mb = 1024 * 1024;
            SIZE_T want = pm.PrivateUsage + 256 * mb;
            want = (std::min)(want, SIZE_T(ms.ullTotalPhys / 100 * 55));
            if (lastMin && (want > lastMin ? want - lastMin : lastMin - want) < 128 * mb)
                return;
            BOOL ok = SetProcessWorkingSetSizeEx(GetCurrentProcess(), want, want + 1024 * mb,
                                                 QUOTA_LIMITS_HARDWS_MIN_ENABLE | QUOTA_LIMITS_HARDWS_MAX_DISABLE);
            const DWORD err = ok ? 0 : GetLastError();
            if (ok)
                lastMin = want;
            uiLog(QString("keep in RAM: minimum %1 MB (uses %2 MB, RAM %3 MB) %4")
                      .arg(want / mb).arg(pm.PrivateUsage / mb).arg(ms.ullTotalPhys / mb)
                      .arg(ok ? QString("ok") : QString("failed %1").arg(err)));
        };
        connect(keepRam, &QTimer::timeout, this, apply);
        keepRam->start();
        QTimer::singleShot(8000, this, apply);
    }

    // Debug logs only: how hard the master limiter works (MIDI songs crackled, 2026-12-06)
    if (timingLogsOn()) {
        QTimer *limLog = new QTimer(this);
        limLog->setInterval(100);
        connect(limLog, &QTimer::timeout, this, [this]() {
            static float worstGr = 0.0f, worstPeak = -100.0f;
            static int ticks = 0, hard = 0;
            const MasterDsp::Meter m = midiPlayer()->midiSynthesizer()->masterMeter();
            worstGr = (std::min)(worstGr, m.grDb);
            worstPeak = (std::max)(worstPeak, m.peakDb);
            if (m.grDb < -6.0f)
                hard++;
            if (++ticks < 50)
                return;
            if (worstGr < -3.0f || worstPeak > -0.5f)
                uiLog(QString("limiter 5 s: worst %1 dB, >6 dB in %2/50, peak %3 dBFS, song gain %4 dB (peak cap %5 dB)")
                          .arg(worstGr, 0, 'f', 1).arg(hard).arg(worstPeak, 0, 'f', 1)
                          .arg(SongLevel::get().gainDb(), 0, 'f', 1).arg(SongLevel::get().capDb(), 0, 'f', 1));
            ticks = hard = 0;
            worstGr = 0.0f;
            worstPeak = -100.0f;
        });
        limLog->start();
    }

    uiLog("start-up: main window: done");
    // Menu
    connect(this, SIGNAL(customContextMenuRequested(const QPoint&)), this, SLOT(showContextMenu(const QPoint&)));
}

MainWindow::~MainWindow()
{
    stop();

    // The video player goes first, unhooked from its picture surface: left to Qt it was deleted
    // after the video widget that owns the surface, and the WMF backend crashed on closing
    // (wmfengine.dll, ~QMediaPlayer -> the surface already gone).
    if (videoPlayer) {
        videoPlayer->stop();
        videoPlayer->setVideoOutput(static_cast<QAbstractVideoSurface *>(nullptr));
        delete videoPlayer;
        videoPlayer = nullptr;
    }


    delete synthMix;

    if (!skipSaveOnExit) {
        settings->setValue("LastOpenDir", Utils::LAST_OPEN_DIR);
        settings->setValue("MidiVolume", player->volume());
    }
    // position + size + monitor, restored by showSavedWindowState()
    settings->setValue("WindowGeometry", saveGeometry());
    if (this->isFullScreen()) {
        settings->setValue("WindowFullScreen", true);
        settings->setValue("WindowMaximized", false);
    } else if (this->isMaximized()) {
        settings->setValue("WindowFullScreen", false);
        settings->setValue("WindowMaximized", true);
    } else {
        settings->setValue("WindowFullScreen", false);
        settings->setValue("WindowMaximized", false);
        settings->setValue("WindowWidth", this->width());
        settings->setValue("WindowHeight", this->height());
    }

    foreach (Song *s, playlist) {
        delete s;
    }

    if (medleyLoader != nullptr) {
        medleyLoader->wait();
    }

    delete player;

    delete detailTimer;

    delete lyricsTimer;
    delete positionTimer;
    delete timer2;
    delete timer1;

    delete db;
    delete settings;

    #ifdef _WIN32
    delete taskbarButton;
    #endif

    delete ui;

    delete updateDetail;
    delete lyrWidget;
    delete bgWidget;

    delete aiStems;          // stops a running separation
    aiStems = nullptr;
    delete sibFill;          // stops the SIB fill (resumes next start)
    sibFill = nullptr;
    delete lyricsIndex;      // stops the lyrics index (resumes next start)
    lyricsIndex = nullptr;
    delete idleSmart;        // a library lookup still running drops its result
    idleSmart = nullptr;
    delete audioMeter;
    audioMeter = nullptr;
#ifdef KM_HAVE_PROCLOOP
    delete ytAudio;
    ytAudio = nullptr;
    PTHKCore::destroyAiVocalEngine(aiEngine);
    aiEngine = nullptr;
#endif
    BASS_Free();
}

// A song that cannot be played: say why, and offer to take it out of the song list
// (database entry only; the file stays on disk), so it doesn't come up again.
void MainWindow::songUnplayable(const QString &reason)
{
    if (idlePlaying) {
        uiLog(QString("idle song unplayable: %1 %2 (%3)").arg(playingSong.id(), playingSong.name(), reason));
        // a few quick retries; after that the normal idle wait (checkIdleMusic) tries again,
        // so a folder of broken files does not loop many times a second
        static QElapsedTimer failClock;
        static int fails = 0;
        if (!failClock.isValid() || failClock.elapsed() > 30000)
            fails = 0;
        failClock.restart();
        if (++fails > 3) {
            idlePlaying = false;
            idleClock.restart();
            return;
        }
        QTimer::singleShot(250, this, [this]() {
            if (idlePlaying && settings->value("IdleMusic/On", false).toBool())
                startNextIdleSong();
        });
        return;
    }
    QMessageBox box(QMessageBox::Warning, tr("ไม่สามารถเล่นเพลงได้"),
                    QString("%1  %2\n\n%3").arg(playingSong.id(), playingSong.name(), reason),
                    QMessageBox::NoButton, dialogParent());
    QPushButton *btnRemove = box.addButton(tr("ลบเพลงนี้ออกจากรายการเพลง"), QMessageBox::DestructiveRole);
    box.addButton(tr("ปิด"), QMessageBox::RejectRole);
    box.setInformativeText(tr("ลบออกจากรายการเพลงเท่านั้น ไฟล์เพลงยังอยู่ในเครื่อง"));
    box.exec();
    if (box.clickedButton() != btnRemove)
        return;

    Song gone(playingSong);
    db->removeSong(gone);
    for (int i = playlist.size() - 1; i >= 0; --i) {     // also out of the queue
        if (playlist[i]->id() == gone.id() && playlist[i]->songType() == gone.songType()
            && playlist[i]->path() == gone.path()) {
            removeFromPlaylist(i);
            if (i < playingIndex)
                playingIndex--;
        }
    }
    ui->detail->setDetail(tr("ลบเพลงแล้ว"), QString("%1  %2").arg(gone.id(), gone.name()));
    ui->detail->show();
    detailTimer->start(3000);
}

// ---- Deleting a song (a wrong copy among same-named songs) ----

bool MainWindow::songLoaded()
{
    if (playingSong.path().isEmpty())
        return false;
    return videoActive || ytActive || mp3Stream || !player->isPlayerStopped();
}

// The file a song in the list plays from, found the way play() looks for it ("" if not found)
QString MainWindow::songFilePath(Song s)
{
    const QString t = s.songType(), p = s.path();
    QStringList c;
    auto in = [&](const QString &dir) {
        if (!dir.isEmpty())
            c << dir + p << dir + "/" + p;
    };
    if (t == "NCN")
        in(db->ncnPath());
    else if (t == "EMK") {
        c << p;
        in(db->hnkPath());
        if (!db->ncnPath().isEmpty())
            c << QFileInfo(db->ncnPath()).dir().absoluteFilePath("EMK") + p;
        in(db->emkPath());
        in(db->ncnPath());
    } else if (t == "SIB") {
        c << p;
        in(db->sibPath());
        if (!db->sibPath().isEmpty())
            c << QDir(db->sibPath()).absoluteFilePath(s.id() + ".sib");
    } else if (t == "HNK")
        in(db->hnkPath());
    else if (t == "KAR")
        in(db->karPath());
    else if (t == "VIDEO")
        in(db->videoPath());
    else if (t == "MP3")
        in(db->mp3Path());
    for (const QString &f : c) {
        const QFileInfo fi(f);
        if (!f.isEmpty() && fi.isAbsolute() && fi.isFile())
            return fi.absoluteFilePath();
    }
    return QString();
}

// Which song, which file: shown before anything is deleted (same-named songs look alike)
bool MainWindow::confirmDeleteSong(Song s, const QString &file, bool *toTrash)
{
    const bool yt = s.songType() == "YOUTUBE";
    QString info = QString("%1  %2").arg(s.id(), s.name()).trimmed();
    if (!s.artist().isEmpty())
        info += " - " + s.artist();
    info += tr("\nชนิด: %1").arg(s.songType());
    info += file.isEmpty() ? tr("\nไฟล์: ไม่พบในเครื่อง")
                           : tr("\nไฟล์: %1").arg(QDir::toNativeSeparators(file));

    QMessageBox box(QMessageBox::Question, tr("ลบเพลง"), tr("ลบเพลงนี้?"), QMessageBox::NoButton, dialogParent());
    box.setInformativeText(info);
    QPushButton *del = box.addButton(yt ? tr("เอาออกจากคิว") : tr("ลบออกจากรายการเพลง"), QMessageBox::DestructiveRole);
    box.addButton(tr("ยกเลิก"), QMessageBox::RejectRole);
    box.setDefaultButton(del);
    QCheckBox *chk = new QCheckBox(yt ? tr("ย้ายไฟล์ที่ดาวน์โหลดไว้ไปถังขยะด้วย (กู้คืนได้)")
                                      : tr("ย้ายไฟล์เพลงไปถังขยะด้วย (กู้คืนได้)"));
    chk->setEnabled(!file.isEmpty());
    box.setCheckBox(chk);
    box.exec();
    if (box.clickedButton() != del)
        return false;
    *toTrash = chk->isChecked() && !file.isEmpty();
    return true;
}

// The song file, its NCN cursor / lyrics files and its AI stems, to the Recycle Bin
void MainWindow::trashSongFiles(Song s, const QString &file)
{
    if (file.isEmpty())
        return;
    if (aiStems)
        aiStems->forget(file);                  // the AI maker lets go of the song and its stems files
    QStringList files { file };
    if (s.songType() == "NCN")
        files << SongDatabase::getCurFilePath(file) << SongDatabase::getLyrFilePath(file);
    files << AiStemMaker::stemPath(file) << AiStemMaker::partPath(file) << AiStemMaker::mapPath(file);
    QStringList left;
    for (const QString &f : files)
        if (!f.isEmpty() && QFile::exists(f) && !left.contains(f))
            left << f;
    trashFilesRetry(left, 0);
}

// The player may hold the file a moment after stopping: try again for a few seconds
void MainWindow::trashFilesRetry(QStringList left, int tries)
{
    for (int i = left.size() - 1; i >= 0; --i)
        if (!QFile::exists(left[i]) || QFile::moveToTrash(left[i]))
            left.removeAt(i);
    if (left.isEmpty())
        return;
    if (tries < 15) {
        QTimer::singleShot(300, this, [this, left, tries]() { trashFilesRetry(left, tries + 1); });
        return;
    }
    for (QString &f : left)
        f = QDir::toNativeSeparators(f);
    QMessageBox::warning(dialogParent(), tr("ลบเพลง"),
                         tr("ย้ายไฟล์ไปถังขยะไม่ได้ (ไฟล์อาจถูกใช้งานอยู่):\n") + left.join("\n"));
}

void MainWindow::deletePlayingSong()
{
    if (!requireShopUnlock(tr("ลบเพลงออกจากคลัง")))
        return;
    if (!songLoaded()) {
        ui->detail->setDetail(tr("ลบเพลง"), tr("ไม่มีเพลงที่กำลังเล่น"));
        ui->detail->show();
        detailTimer->start(3000);
        return;
    }
    Song gone(playingSong);
    const bool yt = gone.songType() == "YOUTUBE";
    const QString file = yt ? ytCopyOf(gone.path()) : songFilePath(gone);
    bool toTrash = false;
    if (!confirmDeleteSong(gone, file, &toTrash))
        return;

    if (yt && ytFetch && ytFetchId == gone.path())
        cancelYtFetch();
    stop();
    for (int i = playlist.size() - 1; i >= 0; --i) {     // every copy of it in the queue
        if (playlist[i]->id() == gone.id() && playlist[i]->songType() == gone.songType()
            && playlist[i]->path() == gone.path()) {
            removeFromPlaylist(i);
            if (i <= playingIndex)
                playingIndex--;                         // the song after it plays next
        }
    }
    if (!yt)
        db->removeSong(gone);
    if (toTrash) {
        if (yt)
            ytForgetCopy(gone.path());
        trashSongFiles(gone, file);
    }
    playingSong = Song();
    ui->detail->setDetail(tr("ลบเพลงแล้ว"), QString("%1  %2").arg(gone.id(), gone.name()).trimmed());
    ui->detail->show();
    detailTimer->start(3000);
    playNext();
}

void MainWindow::deleteSearchSong()
{
    if (!requireShopUnlock(tr("ลบเพลงออกจากคลัง")))
        return;
    if (ui->lbId->text().isEmpty())
        return;                                 // a message is shown, no song
    Song *cur = db->currentSong();
    if (!cur || cur->id().isEmpty())
        return;
    Song s(*cur);
    const QString file = songFilePath(s);
    bool toTrash = false;
    timer2->stop();                             // the search bar stays while the question is open
    if (!confirmDeleteSong(s, file, &toTrash)) {
        timer2->start(search_timeout);
        return;
    }
    db->removeCurrentSong(false);
    if (toTrash)
        trashSongFiles(s, file);
    setFrameSearch(db->searchNext());
    if (ui->frameSearch->isVisible())
        timer2->start(search_timeout);
}

void MainWindow::play(int index, int position)
{
    const bool wasIdle = idlePlaying;
    const bool targetIsMidi = (index >= 0 && index < playlist.size() &&
        (playlist[index]->songType() == "NCN" || playlist[index]->songType() == "EMK" ||
         playlist[index]->songType() == "SIB" ||
         playlist[index]->songType() == "HNK" || playlist[index]->songType() == "KAR"));
    if (!wasIdle && player->isUseMedley() && player->isPlayerPlaying() && targetIsMidi) {
        loadNextMedley(playlist[index]);
        connect(medleyLoader, &MedleyLoader::finished, [this, index](){
            MidiSequencer *seq = player->midiSequencer();
            seq->setEndTick(seq->midiFile()->tickFromBar(seq->currentBar() + 1));
            playingIndex = index - 1;
        });
        return;
    }

    // where a song start spends its time (ui-timing.log, MIDI songs)
    QElapsedTimer startClock;
    startClock.start();
    stop();
    const qint64 tStop = startClock.elapsed();
    idlePlaying = (index == -2) ? true : (index == -1 ? wasIdle : false);
    idleSwitching = false;

    // a new song: no fade left over; it fades in from silence
    fadeTimer->stop();
    fadeDone = nullptr;
    endingSong = false;
    lastLyricPos = -2;
    afterLyrics = false;
    const int effFadeIn = songInMedley() ? 0 : fadeInMs;    // (idle music fades in, medley or not)
    fadeGain = effFadeIn > 0 ? 0.0 : 1.0;
    applyVolume();
    if (effFadeIn > 0)
        startFade(1.0, effFadeIn);
    if (false) fadeGain = fadeInMs > 0 ? 0.0 : 1.0;
    applyVolume();
    if (fadeInMs > 0)
        startFade(1.0, fadeInMs);

    if (index == -1)
        startSongLevel();       // the same song again: its level (a song from the queue: below)

    if (index == -1 && playingSong.songType() == "VIDEO")
    {
        const QString p = isFullPath(playingSong.path())
                              ? playingSong.path() : (db->videoPath() + playingSong.path());
        playVideo(p);
        return;
    }
    if (index == -1 && playingSong.songType() == "MP3")
    {
        const QString p = isFullPath(playingSong.path())
                              ? playingSong.path() : (db->mp3Path() + playingSong.path());
        playVideo(p, false);
        return;
    }
    if (index == -1 && playingSong.songType() == "YOUTUBE")
    {
        playYouTube();
        return;
    }

    if (index == -1 && playingSong.id() != "")
    {
        lyrWidget->reset();
        lyrWidget->show();
        if (secondLyr != nullptr)
        {
            secondLyr->reset();
            secondLyr->show();
        }
        if (position > 0)
        {
            lyrWidget->setSeekPositionCursor(position);
            if (secondLyr != nullptr)
                secondLyr->setSeekPositionCursor(position);
        }

        #ifdef _WIN32
        taskbarButton->progress()->resume();
        taskbarButton->progress()->show();
        #endif

        if (position > 0)
            player->setPositionTick(position);

        player->play();
        positionTimer->start();
        lyricsTimer->start();
        if (!idlePlaying) {
            resetScore();
            scoreTimer->start();
        }
        return;
    }

    if (index >= 0) {
        Song *s = playlist[index];
        playingSong = *s;
        playingIndex = index;

        if (remove_playlist) {
            if ((medleyLoader != nullptr) && medleyLoader->isRunning())
                medleyLoader->wait();   // it may be reading this song
            delete s; // delete playlist in "index"
            playlist.removeAt(index);
            ui->playlistWidget->removeRow(index);
            playingIndex = -1;
        }
    }
    // index == -2 (idle music): playingIndex stays where the queue was, so the next song added
    // (or "next") goes on after the songs already sung, not back to the first one.
    const qint64 tBeforeLevel = startClock.elapsed();
    startSongLevel();
    const qint64 tLevel = startClock.elapsed();
    // the queue's next song: its files read ahead while this one plays
    QTimer::singleShot(3000, this, [this]() { warmNextQueued(); });
    qint64 tRead = -1, tParse = -1;      // reading the song file, making the player's song from it


    // NCN File
    if (playingSong.songType() == "NCN")
    {
        QString p = db->ncnPath() + playingSong.path();
        tRead = startClock.elapsed() - tLevel;
        const bool loaded = player->load(p, true);
        tParse = startClock.elapsed() - tLevel - tRead;
        if (!loaded) {
            songUnplayable(tr("ไม่มีไฟล์ ") + p +
                                 tr("\nหรือไฟล์อาจเสียหายไม่สามารถอ่านได้"));
            return;
        }

        QString curPath = db->getCurFilePath(p);
        if (curPath == "" || !QFile::exists(curPath)) {
            songUnplayable(tr("ไม่มีไฟล์ Cursor รหัส ") + playingSong.id() +
                                 tr("\nหรือไฟล์อาจเสียหายไม่สามารถอ่านได้"));
            return;
        }

        QString lyrPath = db->getLyrFilePath(p);
        if (lyrPath == "" || !QFile::exists(lyrPath)) {
            songUnplayable(tr("ไม่มีไฟล์ Lyrics รหัส ") + playingSong.id() +
                                 tr("\nหรือไฟล์อาจเสียหายไม่สามารถอ่านได้"));
            return;
        }

        lyrWidget->setLyrics(Utils::readLyrics(lyrPath),
            Utils::readCurFile(curPath, player->midiFile()->resorution()));

    }
    else if (playingSong.songType() == "EMK")
    {
        // EMK File (eXtreme Music Karaoke)
        QString p = playingSong.path();
        if (!QFile::exists(p) && !db->hnkPath().isEmpty())
            p = db->hnkPath() + playingSong.path();
        if (!QFile::exists(p) && !db->hnkPath().isEmpty())
            p = db->hnkPath() + "/" + playingSong.path();
        if (!QFile::exists(p) && !db->ncnPath().isEmpty())
            p = QFileInfo(db->ncnPath()).dir().absoluteFilePath("EMK") + playingSong.path();
        if (!QFile::exists(p))
            p = db->ncnPath() + playingSong.path();
        if (!QFile::exists(p))
            p = db->ncnPath() + "/" + playingSong.path();
        if (!QFile::exists(p)) {
            songUnplayable(tr("ไม่มีไฟล์ ") + p);
            return;
        }

        PTHKCore::EmkSong emk = PTHKCore::readEmk(p);
        if (!emk.valid || emk.midData.isEmpty()) {
            songUnplayable(tr("ไฟล์อาจเสียหายไม่สามารถอ่านได้"));
            return;
        }

        QBuffer mid;
        mid.setData(emk.midData);
        tRead = startClock.elapsed() - tLevel;
        const bool loaded = mid.size() >= 14 && player->load(mid, true);
        tParse = startClock.elapsed() - tLevel - tRead;
        if (!loaded) {
            songUnplayable(tr("ไฟล์อาจเสียหายไม่สามารถอ่านได้"));
            return;
        }

        lyrWidget->setLyrics(Utils::readLyrics(emk.lyrData),
            Utils::readCurFile(emk.curData, player->midiFile()->resorution()));
    }
    else if (playingSong.songType() == "SIB")
    {
        QString p = playingSong.path();
        QStringList candidates;
        candidates << p;
        if (!db->sibPath().isEmpty()) {
            candidates << db->sibPath() + "/" + playingSong.path();
            candidates << db->sibPath() + playingSong.path();
            QDir pDir(db->sibPath());
            if (pDir.cdUp()) {
                candidates << pDir.absoluteFilePath(playingSong.path().startsWith('/') ? playingSong.path().mid(1) : playingSong.path());
                candidates << pDir.absolutePath() + playingSong.path();
            }
        }
        candidates << "D:/REA/SIBSIB KARAOKE/SONG/MIDI" + playingSong.path();
        candidates << "D:/REA/SIBSIB KARAOKE/SONG/MIDI/" + playingSong.path();
        candidates << "D:/REA/SIBSIB KARAOKE/SONG/MIDI/SIB" + playingSong.path();
        candidates << "D:/REA/SIBSIB KARAOKE/SONG/MIDI/SIB/" + playingSong.path();
        candidates << "D:/REA/SIBSIB KARAOKE/SONG/MIDI/SIBKLDEMO" + playingSong.path();
        const QChar fc = !playingSong.id().isEmpty() ? playingSong.id().at(0).toUpper() : QChar('S');
        candidates << "D:/REA/SIBSIB KARAOKE/SONG/MIDI/SIBKLDEMO/" + QString(fc) + "/" + playingSong.id() + ".sibkldemo";
        candidates << "D:/REA/SIBSIB KARAOKE/SONG/MIDI/SIBKLDEMO/S/" + playingSong.id() + ".sibkldemo";
        candidates << "D:/REA/SIBSIB KARAOKE/SONG/MIDI/SIBKLDEMO/" + playingSong.id() + ".sibkldemo";
        candidates << "D:/REA/SIBSIB KARAOKE/SONG/MIDI/SIB/" + QString(fc) + "/" + playingSong.id() + ".sib";
        if (!db->sibPath().isEmpty()) {
            QDir sDir(db->sibPath());
            candidates << sDir.absoluteFilePath(playingSong.id() + ".sib");
            candidates << sDir.absoluteFilePath(QString(fc) + "/" + playingSong.id() + ".sib");
            if (sDir.cdUp()) {
                candidates << sDir.absoluteFilePath("SIBKLDEMO/" + QString(fc) + "/" + playingSong.id() + ".sibkldemo");
                candidates << sDir.absoluteFilePath("SIBKLDEMO/" + playingSong.id() + ".sibkldemo");
                candidates << sDir.absoluteFilePath("SIB/" + QString(fc) + "/" + playingSong.id() + ".sib");
                candidates << sDir.absoluteFilePath("SIB/" + playingSong.id() + ".sib");
            }
        }

        bool found = false;
        for (const QString &cand : candidates) {
            if (QFile::exists(cand)) {
                p = cand;
                found = true;
                break;
            }
        }
        if (!found) {
            songUnplayable(tr("ไม่มีไฟล์ ") + p);
            return;
        }

        PTHKCore::SibSong sib = PTHKCore::readSib(p);
        if (!sib.valid || sib.midData.isEmpty()) {
            songUnplayable(tr("ไฟล์อาจเสียหายไม่สามารถอ่านได้"));
            return;
        }

        QBuffer mid;
        mid.setData(sib.midData);
        tRead = startClock.elapsed() - tLevel;
        const bool loaded = mid.size() >= 14 && player->load(mid, true);
        tParse = startClock.elapsed() - tLevel - tRead;
        if (!loaded) {
            songUnplayable(tr("ไฟล์อาจเสียหายไม่สามารถอ่านได้"));
            return;
        }

        lyrWidget->setLyrics(Utils::readLyrics(sib.lyrData),
            Utils::readCurFile(sib.curData, player->midiFile()->resorution()));
        if (secondLyr != nullptr)
            secondLyr->setLyrics(Utils::readLyrics(sib.lyrData),
                Utils::readCurFile(sib.curData, player->midiFile()->resorution()));
    }
    else if (playingSong.songType() == "HNK")
    {
        // HNK File
        QString p = db->hnkPath() + playingSong.path();
        if (!QFile::exists(p)) {
            songUnplayable(tr("ไม่มีไฟล์ ") + p);
            return;
        }

        QBuffer mid;
        mid.setData(HNKFile::midData(p));
        tRead = startClock.elapsed() - tLevel;
        const bool loaded = mid.size() >= 14 && player->load(mid, true);
        tParse = startClock.elapsed() - tLevel - tRead;
        if (!loaded) {
            songUnplayable(tr("ไฟล์อาจเสียหายไม่สามารถอ่านได้"));
            return;
        }

        lyrWidget->setLyrics(Utils::readLyrics(HNKFile::lyrData(p)),
            Utils::readCurFile(HNKFile::curData(p), player->midiFile()->resorution()));

    }
    else if (playingSong.songType() == "KAR")
    {
        // KAR file
        QString p = db->karPath() + playingSong.path();
        if (!QFile::exists(p)) {
            songUnplayable(tr("ไม่มีไฟล์ ") + p);
            return;
        }

        tRead = startClock.elapsed() - tLevel;
        const bool loaded = player->load(p, false);
        tParse = startClock.elapsed() - tLevel - tRead;
        if (!loaded) {
            songUnplayable(tr("ไฟล์อาจเสียหายไม่สามารถอ่านได้"));
            return;
        }

        lyrWidget->setLyrics(player->midiFile()->lyrics(), player->midiFile()->lyricsCursor());
    }
    else if (playingSong.songType() == "VIDEO")
    {
        QString p = isFullPath(playingSong.path())
                        ? playingSong.path() : (db->videoPath() + playingSong.path());
        if (!QFile::exists(p)) {
            songUnplayable(tr("ไม่มีไฟล์ ") + p);
            return;
        }
        playVideo(p);
        return;
    }
    else if (playingSong.songType() == "MP3")
    {
        QString p = isFullPath(playingSong.path())
                        ? playingSong.path() : (db->mp3Path() + playingSong.path());
        if (!QFile::exists(p)) {
            songUnplayable(tr("ไม่มีไฟล์ ") + p);
            return;
        }
        playVideo(p, false);
        return;
    }
    else if (playingSong.songType() == "YOUTUBE")
    {
        playYouTube();
        return;
    }
    else
    {
        return;
    }
    const qint64 tLoad = startClock.elapsed();

    if (secondLyr != nullptr)
        secondLyr->setLyrics(lyrWidget->lyrData(), lyrWidget->curData());

    onPlayerDurationTickChanged(player->durationTick());
    onPlayerDurationMSChanged(player->durationMs());

    #ifdef _WIN32
    taskbarButton->progress()->setValue(0);
    taskbarButton->progress()->setMaximum(player->durationTick());
    taskbarButton->progress()->resume();
    taskbarButton->progress()->show();
    #endif

    // RHM
    ui->rhmWidget->setBeat(MidiHelper::calculateBeats(player->midiFile()), player->beatCount());

    ui->frameSearch->hide();
    ui->playlistWidget->hide();
    ui->chMix->hide();
    ui->expandChMix->hide();

    // SongDetail
    ui->songDetail->setDetail(&playingSong);
    ui->songDetail->adjustSize();
    ui->songDetail->show();
    timer2->start(songDetail_timeout);

    player->setBpmSpeed(playingSong.bpmSpeed());
    player->setTranspose(playingSong.transpose());

    // idle music in medley mode: its own tempo changes too (MidiPlayer::load made it one tempo)
    if (idlePlaying && player->midiFile())
        player->midiSequencer()->setSingleTempo(false);
    if (songInMedley() && player->midiFile() && !player->midiFile()->events().isEmpty()) {
        player->midiSequencer()->setSingleTempo(true);
        const int baseBpm = player->currentBpm() - player->bpmSpeed();
        const int targetBpm = player->medleyBPM() > 0 ? MidiPlayer::fitLockedBpm(player->medleyBPM(), baseBpm, player->medleyKeepFarSongs()) : player->currentBpm();
        player->setBpmSpeed(targetBpm - baseBpm);
        playingSong.setBpmSpeed(player->bpmSpeed());
        player->midiSequencer()->applyAutoMedleyBounds(lyrWidget->curData(),
                                                       playingSong.cutStartBar(),
                                                       playingSong.cutEndBar(),
                                                       lyrWidget->lastActiveLyricTick(),
                                                       player->medleySkipIntro(),
                                                       player->medleyAutoCutOutro(),
                                                       player->medleyWaitBars(),
                                                       player->medleyQuantizeBar(),
                                                       player->medleyIntroLeadInBars());
    }
    if (songInMedley()) {
        if (false) player->midiSequencer()->setCutStartBar(playingSong.cutStartBar());
        if (false) player->midiSequencer()->setCutEndBar(playingSong.cutEndBar());

        lyrWidget->setSeekPositionCursor(player->positionTick());
        if (secondLyr != nullptr)
            secondLyr->setSeekPositionCursor(player->positionTick());
    }

    const qint64 tScreen = startClock.elapsed();
    player->play();
    const qint64 tPlay = startClock.elapsed();
    if (!idlePlaying) {
        db->addHistory(&playingSong);
        resetScore();
        scoreTimer->start();
    }
    dmxLights->setPlaying(true);

    lyrWidget->show();

    if (secondLyr != nullptr)
        secondLyr->show();

    positionTimer->start();
    lyricsTimer->start();

    const int nextMedleyIdx = (remove_playlist ? 0 : playingIndex + 1);
    if (songInMedley() && (nextMedleyIdx >= 0 && nextMedleyIdx < playlist.size())) {
        loadNextMedley(playlist[nextMedleyIdx]);
    }
    uiLog(QString("MIDI start %1 ms: stop %2, level %3, file %4 (read %5, player %6), screen %7, play %8, after %9 (%10 %11)")
          .arg(startClock.elapsed()).arg(tStop).arg(tLevel - tBeforeLevel).arg(tLoad - tLevel)
          .arg(tRead).arg(tParse)
          .arg(tScreen - tLoad).arg(tPlay - tScreen).arg(startClock.elapsed() - tPlay)
          .arg(playingSong.songType(), playingSong.path()));
}

// "Add songs": video / MP3 (+ .lrc) / KAR / MID files go straight into the song database, without
// re-scanning every folder. A file outside the configured folder of its kind is copied into it first,
// so a later full "ปรับปรุง" (update) still finds it.
void MainWindow::showHelpDialog()
{
    QDialog dlg(dialogParent());
    dlg.setWindowTitle(tr("คู่มือการใช้งาน PTHK Karaoke"));
    dlg.resize(760, 640);

    QTextBrowser *text = new QTextBrowser(&dlg);
    text->setOpenExternalLinks(false);
    text->setHtml(tr(
        "<style>h3{color:#3a7bd5;margin:14px 0 4px 0} td{padding:3px 10px} td.k{font-weight:bold;white-space:nowrap}</style>"
        "<p><b>เริ่มง่าย ๆ 3 ขั้น:</b> 1) พิมพ์รหัสหรือชื่อเพลง (หรือกดปุ่ม <i>ค้นหา</i>)  2) กด Enter หรือคลิกเพลงซ้ำ = เข้าคิว  3) เพลงเล่นเอง</p>"

        "<h3>ค้นหาและเพิ่มเพลง</h3>"
        "<table>"
        "<tr><td class=k>พิมพ์ได้เลย</td><td>ค้นรหัส ชื่อเพลง ศิลปิน หรือท่อนเนื้อร้อง (ลืมเปลี่ยนแป้นเป็นไทย หรือพิมพ์ผิดเล็กน้อย ก็ยังเจอ)</td></tr>"
        "<tr><td class=k>ปุ่ม ค้นหา</td><td>เปิดช่องค้นหาด้วยเมาส์ คลิกปุ่มโหมดด้านบนเพื่อเลือกวิธีค้น</td></tr>"
        "<tr><td class=k>↑ ↓  หรือ ← →</td><td>เลื่อนไปเพลงก่อนหน้า / ถัดไปในผลการค้นหา (ล้อเมาส์บนรายการก็ได้)</td></tr>"
        "<tr><td class=k>คลิกเพลงในรายการ</td><td>เลือกเพลงนั้น  คลิกซ้ำหรือดับเบิลคลิก = เพิ่มเข้าคิว</td></tr>"
        "<tr><td class=k>Tab / Shift + Tab</td><td>เปลี่ยนโหมดค้นหา: ทั้งหมด / รหัส / ชื่อเพลง / ศิลปิน / วิดีโอ-MP3 / เนื้อร้อง / ความเร็ว (BPM)</td></tr>"
        "<tr><td class=k>Enter</td><td>เพิ่มเพลงเข้าคิว (ถ้ายังไม่มีเพลงเล่นอยู่ จะเล่นทันที)</td></tr>"
        "<tr><td class=k>Ctrl + ↑ ↓ / Ctrl + ← →</td><td>ตั้งคีย์ / ความเร็ว ให้เพลงที่เลือก ก่อนกด Enter</td></tr>"
        "<tr><td class=k>Esc</td><td>ปิดช่องค้นหา / คิวเพลง</td></tr>"
        "</table>"

        "<h3>ระหว่างเล่นเพลง (มีปุ่มบนแถบล่างทุกอย่าง)</h3>"
        "<table>"
        "<tr><td class=k>F5 / F6 / F7</td><td>เล่น / พัก / หยุด</td></tr>"
        "<tr><td class=k>F8 / F9</td><td>เพลงก่อนหน้า / ข้ามไปเพลงถัดไป</td></tr>"
        "<tr><td class=k>Home</td><td>เริ่มเพลงนี้ใหม่ตั้งแต่ต้น (ปุ่ม <i>เริ่มใหม่</i>)</td></tr>"
        "<tr><td class=k>End</td><td>จบเพลงแบบค่อย ๆ เบาลง แล้วไปเพลงถัดไป (ปุ่ม <i>จบเพลง</i>)</td></tr>"
        "<tr><td class=k>*</td><td>ตัด / คืนเสียงร้องนำ (ปุ่ม <i>ตัดเสียงร้อง</i>)</td></tr>"
        "<tr><td class=k>Insert / Delete</td><td>ขึ้นคีย์ / ลงคีย์ (ปุ่ม <i>คีย์ − +</i>) ทุกชนิดเพลง</td></tr>"
        "<tr><td class=k>Page Up / Page Down</td><td>เร็วขึ้น / ช้าลง (ปุ่ม <i>ความเร็ว − +</i>) กด Shift ด้วย = ทีละ 5 เฉพาะเพลง MIDI "
        "ในเมดเลย์ เพลงถัดไปจะใช้ความเร็วใหม่นี้ด้วย</td></tr>"
        "<tr><td class=k>Ctrl + ↑ / ↓</td><td>เพิ่ม / ลดเสียงหลัก</td></tr>"
        "<tr><td class=k>Alt + ↑ / ↓</td><td>ปรับความดังเฉพาะเพลงนี้ (จำไว้ครั้งหน้า)</td></tr>"
        "<tr><td class=k>Space</td><td>แสดงรายละเอียดเพลงที่เล่นอยู่</td></tr>"
        "<tr><td class=k>F4</td><td>เปิด / ปิด โหมดเมดเลย์ (ต่อเพลงเนียนตามจังหวะ)  F11 = ตั้งค่าเมดเลย์</td></tr>"
        "<tr><td class=k>Ctrl + D / Pause</td><td>ค้างกลอง: ดนตรีหยุดในจังหวะถัดไป เหลือกลองตีรอ กดอีกครั้ง = ลูกส่งแล้วเข้าเพลงต่อพอดีจังหวะ (เพลง MIDI)</td></tr>"
        "<tr><td class=k>Alt + 1 ... 9</td><td>แป้นเสียงเชียร์ / เสียงเอฟเฟกต์  Alt + 0 = ชุดถัดไป  Alt + Backspace = หยุดทั้งหมด</td></tr>"
        "<tr><td class=k>F12</td><td>อัดเสียงร้อง (ดนตรี + ไมค์) เป็นไฟล์ WAV ใน Music\\PTHK Karaoke Recordings</td></tr>"
        "</table>"

        "<h3>คิวเพลง (กด ↑ ↓ เมื่อไม่ได้ค้นหา)</h3>"
        "<table>"
        "<tr><td class=k>↑ ↓ แล้ว Enter</td><td>เลือกเพลงในคิว แล้วเล่นเลย</td></tr>"
        "<tr><td class=k>Delete</td><td>เอาเพลงที่เลือกออกจากคิว (ไม่ได้ลบไฟล์)</td></tr>"
        "<tr><td class=k>+ / −</td><td>เลื่อนเพลงที่เลือกขึ้น (ได้เล่นเร็วขึ้น) / ลง</td></tr>"
        "<tr><td class=k>Ctrl + ← → / ↑ ↓</td><td>ตั้งความเร็ว / คีย์ ของเพลงในคิวก่อนเล่น</td></tr>"
        "<tr><td class=k>Ctrl + S / Ctrl + O</td><td>บันทึก / เปิด รายการคิวเพลง</td></tr>"
        "</table>"

        "<h3>ปุ่ม Delete ทำงานต่างกันตามที่เปิดอยู่</h3>"
        "<table>"
        "<tr><td class=k>Delete ระหว่างเล่น</td><td>ลงคีย์ (ไม่ได้ลบอะไร)</td></tr>"
        "<tr><td class=k>Delete ในคิวเพลง</td><td>เอาเพลงออกจากคิว</td></tr>"
        "<tr><td class=k>Ctrl + Delete</td><td>ลบเพลงออกจากคลังเพลง (ถามยืนยันก่อน เลือกย้ายไฟล์ไปถังขยะได้)</td></tr>"
        "</table>"

        "<h3>ฟีเจอร์อื่น</h3>"
        "<table>"
        "<tr><td class=k>F2</td><td>เพิ่ม / เอาออก จากเพลงโปรด</td></tr>"
        "<tr><td class=k>F3</td><td>เพลงโปรด / เล่นล่าสุด / เพลงฮิต (เมนู <i>คลังเพลง › เพลงโปรดและประวัติ</i>)</td></tr>"
        "<tr><td class=k>F10</td><td>ค้นหาเพลงจาก YouTube แล้วเล่นสด หรือเพิ่มเข้าคิว (ต้องต่ออินเทอร์เน็ต)</td></tr>"
        "<tr><td class=k>เมนู › เสียงพิธีการและเสียงเชียร์</td><td>เสียงพิธีการ / เอฟเฟกต์: เชิญประธาน เพลงชาติ เพลงสรรเสริญ ปรบมือ โห่ แก้วแตก ... "
        "แต่ละหมวดคือโฟลเดอร์ใน <i>.PTHKKaraoke\\เสียงพิธีการ</i> ใส่ไฟล์เสียงลงไปแล้วปุ่มจะขึ้นเอง</td></tr>"
        "<tr><td class=k>Ctrl + L</td><td>ล็อก / ปลดล็อกหน้าจอสำหรับร้าน (กั้นตั้งค่า มิกเซอร์ ลบเพลง ปิดโปรแกรม และเปิดเพลงคลอเมื่อคิวว่าง)</td></tr>"
        "<tr><td class=k>ดับเบิลคลิกบนจอ</td><td>เต็มจอ / หน้าต่างปกติ</td></tr>"
        "<tr><td class=k>Ctrl + K</td><td>คำสั่งทั้งหมด (ค้นหาทุกเมนูและปุ่มลัดในหน้าต่างเดียว)</td></tr>"
        "<tr><td class=k>เมนู / คลิกขวา</td><td>เมนูทั้งหมด  เครื่องมือช่างเสียง (VST, บัส, LED, แยกเสียงมิดี้) อยู่ใน <i>เสียง › ตั้งค่าเสียงขั้นสูง</i> "
        "ตั้งค่ารายการเมนูเพิ่มเติมได้ที่ <i>เครื่องมือและช่วยเหลือ</i></td></tr>"
        "<tr><td class=k>F1</td><td>คู่มือนี้</td></tr>"
        "</table>"

        "<h3>เพิ่มเพลง</h3>"
        "<p>กดปุ่ม <b>เมนู › คลังเพลง › นำเพลงเข้าคลัง</b> หรือลากไฟล์ / โฟลเดอร์มาวางบนจอ เพลงเข้าคลังทันที:<br>"
        "• คาราโอเกะ: NCN (.mid + .lyr + .cur), EMK, SIB, HNK, KAR / MIDI<br>"
        "• วิดีโอ: mp4 mkv avi mpg mpeg wmv vob dat mov m4v ts<br>"
        "• เพลงเสียง: mp3 wav flac m4a aac ogg wma (+ ไฟล์เนื้อร้อง .lrc ชื่อเดียวกัน)<br>"
        "• ไฟล์บีบอัดที่มีเพลง: zip rar 7z<br>"
        "ตั้งชื่อไฟล์แบบ <b>รหัส ชื่อเพลง - ศิลปิน</b> เช่น <i>1001 ใจบางบาง - ศิลปิน.mp4</i> "
        "แล้วค้นด้วยรหัส <b>V1001</b> (วิดีโอ) หรือ <b>M1001</b> (เพลงเสียง)<br>"
        "คลังเพลงทั้งโฟลเดอร์ (NCN / EMK / SIB ...) ตั้งได้ที่ <b>เมนู › คลังเพลง › เลือกโฟลเดอร์คลังเพลงและสแกน</b></p>"

        "<h3>จอที่ 2 (ทีวี / โปรเจกเตอร์)</h3>"
        "<p>กดปุ่ม <b>จอที่ 2</b> เพื่อแสดงเนื้อร้องเต็มจอบนอีกจอ "
        "<b>คลิกขวาบนจอที่ 2</b> เพื่อสลับเต็มจอ / หน้าต่าง, ย้ายไปจออื่น หรือปิด "
        "ปุ่มลัดทั้งหมดใช้ได้ทั้งบนจอหลักและจอที่ 2</p>"));

    QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
    bb->button(QDialogButtonBox::Close)->setText(tr("ปิด"));
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    QVBoxLayout *l = new QVBoxLayout(&dlg);
    l->addWidget(text);
    l->addWidget(bb);
    dlg.exec();
    setFocus();
}
