// MainWindow: Player timers and slots, medley switching, tempo/key, drum pads, playlist files, drum hold, SIB backfill, AI stems for videos
#include "MainWindow_p.h"

void MainWindow::showAboutDialog()
{
    AboutDialog d(dialogParent());
    d.setModal(true);
    d.adjustSize();
    d.setFixedSize(d.size());
    d.exec();
}

void MainWindow::showAboutQtDialog()
{
    QMessageBox::aboutQt(dialogParent());
}

void MainWindow::onPositiomTimerTimeOut()
{
    if (ui->sliderPosition->isSliderDown())
        return;
    int tick = player->positionTick();
    ui->sliderPosition->setValue(tick);
    #ifdef _WIN32
    static int lastTaskbarUpdate = 0;
    if (qAbs(tick - lastTaskbarUpdate) > 200) {
        taskbarButton->progress()->setValue(tick);
        lastTaskbarUpdate = tick;
    }
    #endif
    onPlayerPositionMSChanged(player->positionMs());
    ui->rhmWidget->setCurrentBeat( player->currentBeat() );
    dmxLights->beat(player->currentBeat());
}

void MainWindow::onLyricsTimerTimeOut()
{
    lyrWidget->setPositionCursor(player->positionTick() + 25);
    if (secondLyr != nullptr)
        secondLyr->setPositionCursor(player->positionTick() + 25);
    checkEndAfterLyrics(player->positionTick(), player->durationMs() - player->positionMs());
}

void MainWindow::onPlayerDurationMSChanged(qint64 d)
{
    QDateTime t = QDateTime::fromMSecsSinceEpoch(d);
    ui->lbDuration->setText( locale.toString(t, "mm:ss") );
}

void MainWindow::onPlayerPositionMSChanged(qint64 p)
{
    static qint64 lastSec = -1;
    qint64 curSec = p / 1000;
    if (p != 0 && curSec == lastSec)
        return;
    lastSec = curSec;

    QDateTime t = QDateTime::fromMSecsSinceEpoch(p);
    ui->lbPosition->setText( locale.toString(t, "mm:ss") );
}

void MainWindow::onPlayerDurationTickChanged(int d)
{
    ui->sliderPosition->setMaximum(d);
}

void MainWindow::onSliderPositionPressed()
{
    if (mp3Stream) {
        playAfterSeek = mp3Timer->isActive();
        pause();
        return;
    }
    if (videoActive) {
        playAfterSeek = videoPlayer->state() == QMediaPlayer::PlayingState;
        videoPlayer->pause();
        if (videoAudioTempo)
            BASS_Mixer_ChannelFlags(videoAudioTempo, BASS_MIXER_CHAN_PAUSE, BASS_MIXER_CHAN_PAUSE);
        return;
    }
#ifdef PTHK_WEBENGINE
    if (ytActive) {
        playAfterSeek = !ytPlayer->isPaused();
        return;     // YouTube keeps playing while the slider is dragged; it jumps on release
    }
#endif

    playAfterSeek = player->isPlayerPlaying();
    pause();
}

void MainWindow::onSliderPositionReleased()
{
    if (mp3Stream) {        // slider in milliseconds
        const qint64 ms = ui->sliderPosition->value();
        BASS_Mixer_ChannelSetPosition(mp3Stream, BASS_ChannelSeconds2Bytes(mp3Stream, ms / 1000.0), BASS_POS_BYTE);
        lyrWidget->setSeekPositionCursor(int(ms));
        onPlayerPositionMSChanged(ms);
        if (playAfterSeek)
            resume();
        return;
    }
    if (videoActive) {      // video / MP3 slider is in milliseconds
        const qint64 seekVal = ui->sliderPosition->value();
        videoPlayer->setPosition(seekVal);
        if (videoAudioTempo)
            BASS_Mixer_ChannelSetPosition(videoAudioTempo, BASS_ChannelSeconds2Bytes(videoAudioTempo, seekVal / 1000.0), BASS_POS_BYTE);
        if (mediaIsAudio)
            lyrWidget->setSeekPositionCursor(seekVal);
        if (playAfterSeek) {
            videoPlayer->play();
            if (videoAudioTempo)
                BASS_Mixer_ChannelFlags(videoAudioTempo, 0, BASS_MIXER_CHAN_PAUSE);
        }
        return;
    }
#ifdef PTHK_WEBENGINE
    if (ytActive) {
        qint64 to = ui->sliderPosition->value();
        const qint64 dur = ytPlayer->durationMs();
        if (dur > 3000 && to > dur - 2000)
            to = dur - 2000;
        ytPlayer->seek(to, true);
#ifdef KM_HAVE_PROCLOOP
        if (ytAudio && ytAudio->aiMode())
            aiEngine->reset();
        delayedFrames.clear();
#endif
        return;
    }
#endif

    if (player->isPlayerStopped() && playingSong.id().isEmpty() && !player->midiFile()) {
        ui->sliderPosition->setValue(0);
        return;
    }

    #ifdef _WIN32
    taskbarButton->progress()->setValue(ui->sliderPosition->value());
    #endif

    player->setPositionTick(ui->sliderPosition->value());
    lyrWidget->setSeekPositionCursor(ui->sliderPosition->value());
    if (secondLyr != nullptr)
        secondLyr->setSeekPositionCursor(ui->sliderPosition->value());
    onPlayerPositionMSChanged(player->positionMs());

    // Seek beat
    ui->rhmWidget->setCurrentBeat(player->currentBeat());

    if (playAfterSeek) resume();
}

void MainWindow::on_btnVolumeMute_clicked()
{
    if (isShopStrictLocked()) {
        notifyShopStrictLocked(tr("ปิด/เปิดเสียงหลัก"));
        return;
    }
    if (ui->sliderVolume->isEnabled()) {
        ui->sliderVolume->setEnabled(false);
        ui->btnVolumeMute->setIconFiles(":/Icons/volume-mute-white", ":/Icons/volume-mute-blue");
    } else {
        ui->sliderVolume->setEnabled(true);
        ui->btnVolumeMute->setIconFiles(":/Icons/volume-white", ":/Icons/volume-blue");
    }
    applyVolume();
}

void MainWindow::on_btnPlay_clicked()
{
    if (mp3Stream) {
        if (!mp3Timer->isActive())
            resume();
    } else if (videoActive && videoPlayer->state() == QMediaPlayer::PausedState) {
        resume();
    } else if (videoActive) {
        return;
#ifdef PTHK_WEBENGINE
    } else if (ytActive) {
        if (ytPlayer->isPaused())
            resume();
#endif
    } else if (player->isPlayerPaused()) {
        resume();
    } else {
        if (playingSong.id() != "")
            play(-1);
    }
}


void MainWindow::onSliderVolumeValueChanged(int value)
{
    if (isShopStrictLocked() && midiBaseVolume >= 0 && value != midiBaseVolume) {
        QSignalBlocker b(ui->sliderVolume);
        ui->sliderVolume->setValue(midiBaseVolume);
        notifyShopStrictLocked(tr("ปรับระดับเสียงหลัก"));
        return;
    }
    Q_UNUSED(value);
    applyVolume();

    ui->detail->setDetail(tr("ระดับเสียง"), QString::number(value));
    ui->detail->show();
    detailTimer->start(3000);
    if (this->width() < 1160 && ui->chMix->isVisible()) {
        ui->lcdTime->hide();
    }
}

void MainWindow::switchMedleyLyrics()
{
    lyrWidget->switchToLyricsTemp();
    lyrWidget->setSeekPositionCursor(player->positionTick());
    lyrWidget->update();
    if (!lyricsTimer->isActive())
        lyricsTimer->start();
}

void MainWindow::switchMedleyLyrics2()
{
    if (secondLyr != nullptr) {
        secondLyr->switchToLyricsTemp();
        secondLyr->setSeekPositionCursor(player->positionTick());
        secondLyr->update();
    }
}

void MainWindow::onNextMedleyStarted()
{
    const int index = (remove_playlist ? 0 : playingIndex + 1);

    if (index >= 0 && index < playlist.size()) {
        playingSong = *playlist[index];
        if (remove_playlist) {
            if ((medleyLoader != nullptr) && medleyLoader->isRunning())
                medleyLoader->wait();   // it may be reading this song
            delete playlist.takeAt(index);
            ui->playlistWidget->removeRow(index);
            playingIndex = -1;
        } else {
            playingIndex = index;
        }
        startSongLevel();       // medley: the next song took over
    }

    // 1. Cancel any active fade-out and stale finish callbacks from previous song
    if (fadeTimer && fadeTimer->isActive())
        fadeTimer->stop();
    fadeDone = nullptr;
    fadeGain = 1.0;
    endingSong = false;
    applyVolume();

    // 2. Reset lyric completion tracking for the new song
    lastLyricPos = -2;
    afterLyrics = false;

    // 3. Reset UI & timers
    positionTimer->stop();

    onPlayerDurationTickChanged(player->durationTick());
    onPlayerDurationMSChanged(player->durationMs());
    ui->sliderPosition->setValue(0);
    onPlayerPositionMSChanged(player->positionMs());

    #ifdef _WIN32
    taskbarButton->progress()->setValue(0);
    taskbarButton->progress()->setMaximum(player->durationTick());
    taskbarButton->progress()->resume();
    taskbarButton->progress()->show();
    #endif

    ui->rhmWidget->setBeat(MidiHelper::calculateBeats(player->midiFile()), player->beatCount());

    positionTimer->start();

    if (!lyricsTimer->isActive())
        lyricsTimer->start();

    resetScore();
    scoreTimer->start();
    dmxLights->setPlaying(true);
    db->addHistory(&playingSong);

    ui->frameSearch->hide();
    ui->playlistWidget->hide();
    ui->chMix->hide();
    ui->expandChMix->hide();

    // SongDetail
    ui->songDetail->setDetail(&playingSong);
    ui->songDetail->adjustSize();
    ui->songDetail->show();
    timer2->start(songDetail_timeout);
}

void MainWindow::onNextMedleyAfterStarted()
{
    if (!lyricsTimer->isActive())
        lyricsTimer->start();

    const int nextIdx = (remove_playlist ? 0 : playingIndex + 1);
    if (nextIdx >= 0 && nextIdx < playlist.size()) {
        loadNextMedley(playlist[nextIdx]);
    } else {
        player->unloadNextMedley();
    }
}

void MainWindow::onMedleyCountIn(int beat, int beatsPerBar, int bar, int totalBars)
{
    ui->rhmWidget->setCurrentBeat(beat);
    QString countStr;
    for (int b = 1; b <= beatsPerBar; ++b) {
        if (b == beat)
            countStr += QString(" [ %1 ] ").arg(b);
        else
            countStr += QString(" %1 ").arg(b);
    }
    const int barsLeft = qMax(1, totalBars - bar + 1);
    const QString next = nextMedleyTitle.isEmpty() ? tr("เพลงถัดไป") : nextMedleyTitle;
    ui->detail->setDetail(tr("ลูกส่ง: อีก %1 ห้อง %2 เข้าเพลง %3").arg(barsLeft).arg(QChar(0x2192)).arg(next),
                          tr("ห้อง %1/%2   จังหวะ: %3").arg(bar).arg(totalBars).arg(countStr.trimmed()));
    ui->detail->show();
    detailTimer->start(1200);
}

void MainWindow::onPlayerThreadFinished()
{
    if (player->isUseMedley() && medleyLoader != nullptr && medleyLoader->isRunning()) {
        medleyLoader->wait();
        if (player->midiSequencerTemp() != nullptr) {
            player->onSeqFinished();
            return;
        }
    }
    if (player->isPlayerFinished()) {
        playNext();
    }
}

void MainWindow::onDbUpdateChanged(int v)
{
    int p = (100 * v / db->updateCount());
    if (p < 0) p = 0;
    updateDetail->setValue(QString::number(p) + "%");
}

void MainWindow::onDetailTimerTimeout()
{
     ui->detail->hide();
     if (settings->value("ShowClock", true).toBool())
         ui->lcdTime->show();
}

// clock and beat box at the top right: as chosen in the menu (หน้าจอ)
void MainWindow::applyCornerDisplay()
{
    ui->lcdTime->setVisible(settings->value("ShowClock", true).toBool() && !ui->detail->isVisible());
    ui->rhmWidget->setVisible(settings->value("ShowRhythm", true).toBool());
}

void MainWindow::addBpmSpeed(int speed)
{
    // Shift + PageUp/PageDown = 5 BPM steps.
    if (QApplication::keyboardModifiers() & Qt::ShiftModifier)
        speed *= 5;

    const int oldBpm = player->currentBpm();
    int bpm = oldBpm + speed;
    int bpmSp = player->bpmSpeed() + speed;

    player->setBpmSpeed(bpmSp);

    // Medley with a locked tempo: the change becomes the new lock, so the following
    // songs keep the tempo the operator just chose (scaled, so a half-time ballad
    // nudged by 1 BPM moves the lock by 2).
    if (songInMedley() && player->medleyBPM() > 0 && oldBpm > 0) {
        const int newLock = qBound(40, int(player->medleyBPM() * double(bpm) / oldBpm + 0.5), 250);
        if (newLock != player->medleyBPM()) {
            player->setMedleyBPM(newLock);
            player->saveMedleySettings();
            // Re-prepare the queued next song with the new tempo (debounced while keys repeat).
            if (!medleyRetempoTimer) {
                medleyRetempoTimer = new QTimer(this);
                medleyRetempoTimer->setSingleShot(true);
                connect(medleyRetempoTimer, &QTimer::timeout, this, [this]() {
                    const int nextIdx = (remove_playlist ? 0 : playingIndex + 1);
                    // Not while the next song is already starting (its bridge is playing).
                    const bool nextStarted = player->midiSequencerTemp() != nullptr
                                             && player->midiSequencerTemp()->isRunning();
                    if (player->isUseMedley() && !player->isPlayerStopped() && !nextStarted
                        && nextIdx >= 0 && nextIdx < playlist.size())
                        loadNextMedley(playlist[nextIdx]);
                });
            }
            medleyRetempoTimer->start(700);
        }
    }

    if (playingSong.id() != "")
        playingSong.setBpmSpeed(bpmSp);
    // remembered for the song; not in medley, where the tempo follows the medley lock
    if (!songInMedley())
        rememberPlayingSpeed(bpmSp);
    ui->songDetail->setDetail(&playingSong);
    ui->songDetail->adjustSize();

    QString value = QString::number(bpm);
    if (bpmSp != 0) {
        value += bpmSp > 0 ? " (+" : " (";
        value += QString::number(bpmSp) + ")";
    }

    if (songInMedley() && player->medleyBPM() > 0)
        value += tr("  • เมดเลย์ ") + QString::number(player->medleyBPM());

    ui->detail->setDetail(tr("ความเร็ว"), value);
    ui->detail->show();
    detailTimer->start(3000);
    if (this->width() < 1160 && ui->chMix->isVisible()) {
        ui->lcdTime->hide();
    }
}

void MainWindow::preSetBpmSpeed(int speed)
{
    Song *song = db->currentSong();
    song->setBpmSpeed(speed);
    searchBoxChangeBpm = true;

    QString s;
    if (speed > 0)
        s = "+" + QString::number(speed);
    else
        s = QString::number(speed);

    ui->lbSearch->setText(tr("ความเร็ว : ") + QString::number(song->tempo() + speed) + " (" + s + ")");
    timer2->start(search_timeout);
}

void MainWindow::preSetTranspose(int transpose)
{
    Song *song = db->currentSong();
    song->setTranspose(transpose);
    searchBoxChangeBpm = true;

    QString s;
    if (transpose > 0)
        s = "+" + QString::number(transpose);
    else
        s = QString::number(transpose);


    ui->lbSearch->setText(tr("คีย์เพลง : ") + s );
    timer2->start(search_timeout);
}

void MainWindow::sendDrumPads(QKeyEvent *key, bool noteOn)
{
    MidiEvent e;
    e.setChannel(9);

    if (noteOn) {
        e.setData2(100);
        e.setEventType(MidiEventType::NoteOn);
    } else {
        e.setData2(0);
        e.setEventType(MidiEventType::NoteOff);
    }

    switch (key->key()) {
        case DrumPadsKey::bassDrum:
            e.setData1(36);
            player->sendEvent(e);
            break;
        case DrumPadsKey::snare:
            e.setData1(38);
            player->sendEvent(e);
            break;
        case DrumPadsKey::hihatClose:
            e.setData1(42);
            player->sendEvent(e);
            break;
        case DrumPadsKey::hihatOpen:
            e.setData1(46);
            player->sendEvent(e);
            break;
        case DrumPadsKey::cowbell:
            e.setData1(56);
            player->sendEvent(e);
            break;
        case DrumPadsKey::tambourine:
            e.setData1(54);
            player->sendEvent(e);
            break;
        case DrumPadsKey::tom1:
            e.setData1(50);
            player->sendEvent(e);
            break;
        case DrumPadsKey::tom2:
            e.setData1(48);
            player->sendEvent(e);
            break;
        case DrumPadsKey::crashCymbal:
            e.setData1(49);
            player->sendEvent(e);
            break;
        default:
            break;
    }
}

void MainWindow::savePlaylist()
{
    if (playlist.count() == 0)
        return;

    QString fileName = QFileDialog::getSaveFileName(this, tr("บันทึกรายการเล่น"),
                                                    Utils::LAST_OPEN_DIR,
                                                    APP_PLAYLIST_FILTER_TEXT);

    if (fileName == "")
        return;

    Utils::LAST_OPEN_DIR = QFileInfo(fileName).dir().absolutePath();

    if (!Utils::savePlaylist(fileName, playlist))
    {
        QMessageBox::critical(this, tr("บันทึกรายการเล่นล้มเหลว"),
                              tr("ไม่สามารถบันทึกรายการเล่นได้\nโปรดลองอีกครั้ง"));
    }
}

void MainWindow::loadPlaylist()
{
    if (isShopStrictLocked()) {
        notifyShopStrictLocked(tr("เปิดรายการเล่น"));
        return;
    }
    QString fileName = QFileDialog::getOpenFileName(this, tr("เปิดรายการเล่น"),
                                                    Utils::LAST_OPEN_DIR,
                                                    APP_PLAYLIST_FILTER_TEXT);

    if (fileName == "")
        return;

    Utils::LAST_OPEN_DIR = QFileInfo(fileName).dir().absolutePath();

    QList<Song*> songs;
    if (Utils::loadPlaylist(fileName, songs))
    {
        if ((medleyLoader != nullptr) && medleyLoader->isRunning())
            medleyLoader->wait();   // it may be reading one of the songs deleted here
        for (Song *s : playlist)
            delete s;
        playlist.clear();
        playlist = songs;
        ui->playlistWidget->setPlaylist(playlist);
        playingIndex = -1;
    }
    else
    {
        QMessageBox::critical(this, tr("เปิดรายการเล่นล้มเหลว"),
                              tr("ไม่สามารถเปิดรายการเล่นได้\nโปรดลองอีกครั้ง"));
    }
}

// Drum hold ("ค้างจังหวะกลอง"): MIDI songs only (audio songs have no separate drums)
// Drum hold banner: a blinking orange strip at the top of the screen, so nobody forgets
// the band is waiting. 1 = stopping at the next bar, 2 = holding, 3 = fill, 0 = off.
void MainWindow::showDrumHoldBanner(int state)
{
    if (state == 0) {
        if (drumHoldBlink) drumHoldBlink->stop();
        if (drumHoldBanner) drumHoldBanner->hide();
        return;
    }
    if (!drumHoldBanner) {
        drumHoldBanner = new QLabel(this);
        drumHoldBanner->setAlignment(Qt::AlignCenter);
        drumHoldBanner->setAttribute(Qt::WA_TransparentForMouseEvents);
        QFont f = drumHoldBanner->font();
        f.setPointSize(16);
        f.setBold(true);
        drumHoldBanner->setFont(f);
        drumHoldBlink = new QTimer(this);
        drumHoldBlink->setInterval(500);
        connect(drumHoldBlink, &QTimer::timeout, this, [this]() {
            const bool on = drumHoldBanner->property("lit").toBool();
            drumHoldBanner->setProperty("lit", !on);
            drumHoldBanner->setStyleSheet(QString("QLabel{color:#111;border-radius:10px;padding:8px 22px;"
                                                  "background:%1;border:2px solid #fde68a;}")
                                          .arg(on ? "rgba(245,158,11,0.55)" : "rgba(245,158,11,0.95)"));
        });
    }
    QString text;
    if (state == 1)
        text = tr("ค้างกลอง: ดนตรีจะหยุดในจังหวะถัดไป");
    else if (state == 2)
        text = tr("ค้างจังหวะกลองอยู่  |  กดปุ่ม \"ส่งเข้าเพลง\" หรือ Ctrl+D เพื่อลูกส่งเข้าเพลงต่อ");
    else
        text = tr("ลูกส่ง... เข้าเพลงต่อในห้องถัดไป");
    drumHoldBanner->setText(text);
    drumHoldBanner->adjustSize();
    drumHoldBanner->move((width() - drumHoldBanner->width()) / 2, qMax(8, height() / 12));
    drumHoldBanner->setProperty("lit", true);   // first frame: bright
    drumHoldBanner->setStyleSheet("QLabel{color:#111;border-radius:10px;padding:8px 22px;"
                                  "background:rgba(245,158,11,0.95);border:2px solid #fde68a;}");
    drumHoldBanner->show();
    drumHoldBanner->raise();
    if (state == 2)
        drumHoldBlink->start();
    else
        drumHoldBlink->stop();         // steady while stopping / during the fill
}

void MainWindow::toggleDrumHold()
{
    if (videoActive || ytActive || mp3Stream || !player->isPlayerPlaying()) {
        ui->detail->setDetail(tr("ค้างจังหวะกลอง"), tr("ใช้ได้กับเพลง MIDI ที่กำลังเล่นเท่านั้น"));
        ui->detail->show();
        detailTimer->start(2500);
        return;
    }
    player->toggleDrumHold();
}

void MainWindow::startSibBackfill()
{
    if (!db || db->sibPath().isEmpty() || (sibFill && sibFill->running()))
        return;
    {
        QSqlQuery q(*db->database());
        if (!q.exec("SELECT 1 FROM songs WHERE songtype = 'SIB' AND (lyrics IS NULL OR lyrics = '') LIMIT 1") || !q.next())
            return;     // nothing to fill
    }
    delete sibFill;
    sibFill = new SibBackfill();
    // works silently in the background (no messages on screen)
    sibFill->onProgress = nullptr;
    sibFill->onFinished = nullptr;
    sibFill->start(db->database()->databaseName(), db->sibPath());
}

// The AI separation thread (see AiStems.h), made on first use, with the model chosen now.
void MainWindow::ensureAiStems()
{
    if (!aiStems) {
        aiStems = new AiStemMaker();
        if (timingLogsOn())
            aiStems->onLog = [](const QString &line) { uiLog(line); };
        aiStems->onDone = [this](const QString &f, bool ok, const QString &err) {
            QMetaObject::invokeMethod(this, [this, f, ok, err]() {
                const QString name = QFileInfo(f).completeBaseName();
                uiLog(QString("AI stems %1: %2 %3").arg(ok ? "done" : "failed", name, err));
                if (!ok && !ytPrepFile.isEmpty() && QFileInfo(ytPrepFile) == QFileInfo(f)) {
                    ytPrepGiveUp(QString("YouTube %1: the AI failed, plays without waiting").arg(ytPrepId));
                    return;
                }
                if (ok && QFileInfo(videoAudioFile) == QFileInfo(f)) {
                    measureCutStems();          // the cut sound's loudness, now that the whole song is made
                    return;                     // the playing song: its AI sound is already heard
                }
                if (!ok && QFileInfo(videoAudioFile) != QFileInfo(f) && !isSongPlaying())
                    return;                     // a song in the queue: no message on the screen
                ui->detail->setDetail(ok ? tr("AI แยกเสียงร้องเสร็จ") : tr("AI แยกเสียงร้องไม่สำเร็จ"),
                                      ok ? tr("%1 — ตัดเสียงร้องได้สะอาดทันทีเมื่อเล่นเพลงนี้").arg(name)
                                         : tr("%1 — %2").arg(name, err));
                ui->detail->show();
                detailTimer->start(6000);
            }, Qt::QueuedConnection);
        };
        aiStems->onGpuLost = [this](const QString &) {
            QMetaObject::invokeMethod(this, [this]() {
                ui->detail->setDetail(tr("การ์ดจอไม่ตอบสนอง"), tr("AI ตัดเสียงร้องเปลี่ยนไปใช้ CPU แทน (จนกว่าจะเปิดโปรแกรมใหม่)"));
                ui->detail->show();
                detailTimer->start(6000);
            }, Qt::QueuedConnection);
        };
    }
    aiStems->configure(QFileInfo(YtTools::toolsDir()).absolutePath() + "/models",
                       PerfMode::aiModel(settings->value("YtAiModel", "light").toString()),   // same default as the settings page
                       settings->value("YtAiDevice", 0).toInt() == 2);     // CPU unless "GPU" was chosen
    aiStems->setMaxThreads(PerfMode::aiMakerThreads());
    updateAiStemsBackground();
}

// AI separation of a song file in the background (e.g. a clip just downloaded)
void MainWindow::enqueueAiStems(const QString &file)
{
    if (file.isEmpty() || AiStemMaker::hasStems(file))
        return;
    ensureAiStems();
    aiStems->enqueue(file);
}

// Background separation takes CPU: only while no video / YouTube song plays (a song playing with
// the vocal cut on is separated anyway, from its play position on).
void MainWindow::updateAiStemsBackground()
{
    // Queued songs are prepared also while a song plays (ytQueueTick); with a picture on the screen
    // the maker paces itself on the graphics card (AiStemMaker::setPaced)
    if (aiStems) {
        // while the song waiting to start is downloading, no other AI work (the CPU / graphics
        // card for its conversion; then its own AI comes first as the focus)
        aiStems->setBackgroundAllowed(ytPrepId.isEmpty() || !ytPrepFile.isEmpty());
        aiStems->setPaced(videoActive || ytActive);
    }
}

// At start: downloaded clips whose separation is not finished go on in the background.
void MainWindow::resumeAiStems()
{
    if (!db)
        return;
    const QString models = QFileInfo(YtTools::toolsDir()).absolutePath() + "/models";
    const QString model = PerfMode::aiModel(settings->value("YtAiModel", "light").toString());
    if (!QFile::exists(models + "/" + AiVocalEngine::model(model)->file))
        return;                                 // the AI was never used: nothing to go on with
    QString dir = QDir::fromNativeSeparators(db->videoPath());
    while (dir.endsWith('/'))
        dir.chop(1);
    // What a download that was cut short left behind (yt-dlp's parts and single streams, e.g. a
    // picture-only "name.f136.mp4"): never a song - the AI failed on one (BASS error 17) - and
    // removed when older than an hour (a download running now is younger).
    // The folder is read on a worker: on a portable USB hard disk the listing (~200 clips, each
    // with its stems file looked up) held the screen 1.4 s (2026-12-12).
    QPointer<MainWindow> self(this);
    std::thread([self, dir]() {
        static const QRegularExpression leftover("(\\.part|\\.ytdl|\\.part-Frag\\d+|\\.f\\d+\\.(mp4|webm|m4a|mkv))$");
        const QDateTime old = QDateTime::currentDateTime().addSecs(-3600);
        int removed = 0;
        for (const QFileInfo &fi : QDir(dir + "/YouTube").entryInfoList(QDir::Files)) {
            if (!leftover.match(fi.fileName()).hasMatch() || fi.lastModified() > old)
                continue;
            const QString f = fi.absoluteFilePath();
            if (QFile::remove(f))
                ++removed;
            for (const char *ext : { ".ai.wav", ".ai.part.wav", ".ai.part.map" })
                QFile::remove(f + ext);
        }
        QStringList todo;
        const QFileInfoList files = QDir(dir + "/YouTube").entryInfoList({ "*.mp4", "*.mkv", "*.webm", "*.mov" }, QDir::Files);
        for (const QFileInfo &fi : files)
            if (!leftover.match(fi.fileName()).hasMatch() && !AiStemMaker::hasStems(fi.absoluteFilePath()))
                todo << fi.absoluteFilePath();
        QMetaObject::invokeMethod(qApp, [self, removed, todo]() {
            if (!self)
                return;
            if (removed)
                uiLog(QString("YouTube folder: %1 leftover file(s) of unfinished downloads removed").arg(removed));
            for (const QString &f : todo)
                self->enqueueAiStems(f);
        }, Qt::QueuedConnection);
    }).detach();
}

// Video / MP3 song sound through the BASS main mixer: vocal cut (AI parts + fast cut, see
// StemMixer in AiStems.h), key change, master volume and equalizer.
bool MainWindow::startVideoAudioStream(const QString &path)
{
    stopVideoAudioStream();
    videoPitch = 0;

    MidiSynthesizer *synth = player ? player->midiSynthesizer() : nullptr;
    const DWORD mixer = (synth && synth->isOpened()) ? synth->mainMixerHandle() : 0;
    if (!mixer)
        return false;

    videoAudioStream = BASS_StreamCreateFile(FALSE, path.utf16(), 0, 0,
                                             BASS_STREAM_DECODE | BASS_SAMPLE_FLOAT | BASS_UNICODE);
    if (!videoAudioStream)
        return false;

    videoAudioTempo = BASS_FX_TempoCreate(videoAudioStream, BASS_STREAM_DECODE | BASS_SAMPLE_FLOAT | BASS_FX_FREESOURCE);
    if (!videoAudioTempo) {
        BASS_StreamFree(videoAudioStream);
        videoAudioStream = 0;
        return false;
    }

    BASS_CHANNELINFO info;
    BASS_ChannelGetInfo(videoAudioStream, &info);
    const int freq = info.freq ? int(info.freq) : 44100;

    if (info.chans == 2) {
        // on the song's own sound (before the key change), which knows its position: the AI parts
        // are read from the stems file at the same place
        QElapsedTimer t;
        t.start();
        ensureAiStems();
        const qint64 tEnsure = t.restart();
        videoStemMixer = new StemMixer(aiStems->track(path), freq);
        uiLog(QString("video sound: AI ready %1 ms, stems track %2 ms").arg(tEnsure).arg(t.elapsed()));
        // one cut method for the whole song: on a PC where the AI is slower than the song, the
        // fast cut from start to end (it used to go between the AI cut and the voice: loud / quiet)
        videoAiFastSong = settings->value("YtCutAi", false).toBool() && aiTooSlowFor(path);
        if (videoAiFastSong)
            uiLog(QString("video sound: AI too slow on this PC (%1 s per %2 s window, level %3), fast cut for the whole song: %4")
                  .arg(aiMakerSec(), 0, 'f', 2).arg(double(AiWindowSeparator::STEP) / AiVocalEngine::SR, 0, 'f', 2)
                  .arg(PerfMode::key(PerfMode::level()), QFileInfo(path).fileName()));
        BASS_ChannelSetDSP(videoAudioStream, &MainWindow::videoVocalDspCallback, this, 0);
        BASS_ChannelSetSync(videoAudioStream, BASS_SYNC_SETPOS | BASS_SYNC_MIXTIME, 0, &MainWindow::videoSetPosSync, this);
    }
    videoAudioFile = path;
    aiCutNoticeShown = false;

    if (!BASS_Mixer_StreamAddChannel(mixer, videoAudioTempo, BASS_MIXER_CHAN_NORAMPIN | BASS_MIXER_CHAN_PAUSE)) {
        BASS_StreamFree(videoAudioTempo);
        videoAudioTempo = videoAudioStream = 0;
        delete videoStemMixer;
        videoStemMixer = nullptr;
        videoAudioFile.clear();
        return false;
    }

    setVideoAudioVolume();
    applyVideoVocalCut();
    // the song's key: from the queue, else the one remembered for it
    videoPitch = rememberedKey();
    if (videoPitch != 0)
        BASS_ChannelSetAttribute(videoAudioTempo, BASS_ATTRIB_TEMPO_PITCH, float(videoPitch));
    return true;
}

void MainWindow::stopVideoAudioStream()
{
    if (videoAudioTempo) {
        MidiSynthesizer *synth = player ? player->midiSynthesizer() : nullptr;
        const DWORD mixer = (synth && synth->isOpened()) ? synth->mainMixerHandle() : 0;
        if (mixer)
            BASS_Mixer_ChannelRemove(videoAudioTempo);
        BASS_StreamFree(videoAudioTempo);       // frees videoAudioStream and its DSP too
        videoAudioTempo = 0;
        videoAudioStream = 0;
    }
    delete videoStemMixer;
    videoStemMixer = nullptr;
    videoAudioFile.clear();
    if (aiStems)
        aiStems->clearFocus();
}

void MainWindow::videoVocalDspCallback(HDSP, DWORD, void *buffer, DWORD length, void *user)
{
    MainWindow *self = static_cast<MainWindow *>(user);
    if (self && self->videoStemMixer)
        self->videoStemMixer->process(static_cast<float *>(buffer), int(length / (2 * sizeof(float))));
}

// the song's sound was moved (seek / resync with the picture): the stems follow
void MainWindow::videoSetPosSync(HSYNC, DWORD channel, DWORD, void *user)
{
    MainWindow *self = static_cast<MainWindow *>(user);
    if (self && self->videoStemMixer) {
        const QWORD pos = BASS_ChannelGetPosition(channel, BASS_POS_BYTE);
        if (pos != QWORD(-1))
            self->videoStemMixer->setPosition((long long)(pos / (2 * sizeof(float))));
    }
}

void MainWindow::applyVideoVocalCut()
{
    if (!videoStemMixer)
        return;
    const bool cut = ui->chMix->isMuteVoice() && !keepIdleVocal();
    const bool aiMode = settings->value("YtCutAi", false).toBool();
    videoStemMixer->setLevels(settings->value("YtVocalLevel", 0).toInt() / 100.0f,
                              settings->value("YtMusicLevel", 100).toInt() / 100.0f);
    videoStemMixer->setFallbackFast(!aiMode || videoAiFastSong);   // AI mode: the voice stays until the AI is ready (no echo)
    videoStemMixer->setUseStems(!videoAiFastSong);
    videoStemMixer->setCut(cut);
    songLevelCutChanged();                      // the karaoke sound is quieter: measured again
    measureCutStems();                          // (from its AI stems when the whole song is made)
    if (audioMeter)
        audioMeter->setStemVocalGain(1.0f);
    ensureAiStems();                            // takes a newly chosen model for new work
    if (!aiPrepareVideo()) {
        aiStems->clearFocus();                  // no AI work for this song
        return;
    }
    // the windows from the play position on are made first (the cut button shows how far it is)
    if (!videoStemMixer->stems()->complete.load())
        aiStems->setFocus(videoAudioFile, videoAudioPositionMs() / 1000.0);
    updateCutButton();
}

// The AI separates the playing video / MP3 song: AI mode, and the cut is on or "prepare from the
// start of the song" is set (then the cut is ready by the time it is wanted).
bool MainWindow::aiPrepareVideo() const
{
    if (keepIdleVocal())
        return false;
    return videoStemMixer && !videoAiFastSong && settings->value("YtCutAi", false).toBool()
           && (ui->chMix->isMuteVoice() || settings->value("YtAiPreStart", true).toBool());
}

// The cut button tells whether the AI cut is ready: a ring around its icon fills up while the
// copy downloads / the AI separates (with the percent), and is full when the AI sound is there.
void MainWindow::updateCutButton()
{
    if (!btnMuteVocal)
        return;
    ytCopyPendingTick();
    ytPrepTick();
    ytQueueTick();
    if (!btnMuteVocal)
        return;
    int ring = -1;
    QString tip = tr("ปิด / เปิด เสียงร้องนำ (*)");
    int aiPct = 0;
    if (!ytPrepId.isEmpty()) {
        ring = ytPrepPct;
        tip = tr("กำลังเตรียมตัดเสียงร้อง (%1%)\nเพลงจะเริ่มเองเมื่อพร้อม").arg(ytPrepPct);
    } else if (ytActive && !ytCopyPending.isEmpty()) {
        if (ytCopyAiReadyAt(ui->sliderPosition->value(), &aiPct)) {
            ring = 100;
            tip = tr("AI พร้อมตัดเสียงร้องตรงนี้แล้ว (*)");
        } else {
            ring = qBound(60, 60 + aiPct * 39 / 100, 99);
            tip = tr("AI กำลังแยกเสียงร้อง (%1%)\n"
                     "กดไว้ได้เลย: เมื่อพร้อมตรงที่เล่นอยู่จะตัดเสียงร้องให้เอง").arg(ring);
        }
    } else if (ytActive && ytFetchOnline) {
        ring = qBound(0, ytFetchPct * 60 / 100, 59);
        tip = ytFetchConverting
                ? tr("กำลังแปลงเสียงให้ใส ก่อนตัดเสียงร้องด้วย AI (%1%)\n"
                     "กดไว้ได้เลย: เมื่อพร้อมจะตัดเสียงร้องให้เอง").arg(ytFetchPct)
                : tr("กำลังโหลดเพลงลงเครื่องเพื่อตัดเสียงร้องด้วย AI (%1%)\n"
                     "กดไว้ได้เลย: เมื่อพร้อมจะตัดเสียงร้องให้เอง").arg(ytFetchPct);
    } else if (videoStemMixer && settings->value("YtCutAi", false).toBool()) {
        const std::shared_ptr<StemTrack> t = videoStemMixer->stems();
        BASS_CHANNELINFO ci;
        const double rate = (videoAudioStream && BASS_ChannelGetInfo(videoAudioStream, &ci) && ci.freq) ? ci.freq : 44100.0;
        const long long f = (long long)(videoStemMixer->position() * AiVocalEngine::SR / rate);
        if (t->complete.load() || (t->frameReady(f) && t->frameReady(f + 3LL * AiVocalEngine::SR))) {
            ring = 100;
            tip = tr("AI พร้อมตัดเสียงร้องตรงนี้แล้ว (*)");
        } else if (aiPrepareVideo()) {
            ring = (t->ready.load() && t->nWin > 0) ? qBound(0, t->doneCount.load() * 100 / t->nWin, 99) : 0;
            tip = tr("AI กำลังแยกเสียงร้อง (ทำไปแล้ว %1% ของเพลง)\n"
                     "กดไว้ได้เลย: เมื่อ AI พร้อมตรงที่เล่นอยู่จะตัดเสียงร้องให้เอง").arg(ring);
        }
    }
    cutWaiting = ring >= 0 && ring < 100;
    btnMuteVocal->setRing(ring);
    const char *micIcon = btnMuteVocal->isChecked() ? "micOff" : "mic";
    btnMuteVocal->setIconFn(BarIcons::byName(micIcon), BarIcons::colorOf(QString::fromLatin1(micIcon)));
    if (btnMuteVocal->toolTip() != tip)
        btnMuteVocal->setToolTip(tip);
}

bool MainWindow::songIsRunning()
{
    if (mp3Stream)
        return mp3Timer->isActive();
    if (videoActive)
        return videoPlayer->state() == QMediaPlayer::PlayingState;
#ifdef PTHK_WEBENGINE
    if (ytActive)
        return ytPlayer && !ytPlayer->isPaused();
#endif
    return player->isPlayerPlaying() && !player->isPlayerPaused();
}

// key down / up for any kind of song (the same as the Delete / Insert keys while playing)
void MainWindow::changeSongKey(int step)
{
    if (ytActive) {
        changeYtKey(step);
        return;
    }
    if (videoActive && videoAudioTempo) {
        changeVideoKey(step);
        return;
    }
    playingSong.setTranspose(player->transpose() + step);
    player->setTranspose(player->transpose() + step);
    const int trp = player->transpose();
    rememberPlayingKey(trp);
    ui->songDetail->setDetail(&playingSong);
    ui->songDetail->adjustSize();
    ui->detail->setDetail(tr("คีย์เพลง "), trp > 0 ? "+" + QString::number(trp) : QString::number(trp));
    ui->detail->show();
    detailTimer->start(3000);
}

// slower / faster from the bar (the same as Page Down / Page Up while playing); MIDI songs only
void MainWindow::changeSongTempo(int step)
{
    if (!songLoaded()) {
        ui->detail->setDetail(tr("ความเร็ว "), tr("ยังไม่มีเพลงเล่นอยู่  (ตั้งความเร็วเพลงก่อนเล่น: Ctrl + ← → ในช่องค้นหา)"));
        ui->detail->show();
        detailTimer->start(3000);
        return;
    }
    if (ytActive || videoActive) {
        ui->detail->setDetail(tr("ความเร็ว "), tr("ปรับได้เฉพาะเพลง MIDI (NCN / EMK / SIB / KAR)"));
        ui->detail->show();
        detailTimer->start(3000);
        return;
    }
    addBpmSpeed(step);
}

// A song entering the queue gets its remembered key / speed, unless it was given one already
// (in the search box or the queue).
void MainWindow::applyRememberedPrefs(Song *s)
{
    if (!s || !db)
        return;
    measureSongFile(s);         // video / MP3: its loudness, in the background, before it plays
    int t = 0, sp = 0;
    if (!db->songPrefs(s->songType(), s->path(), &t, &sp))
        return;
    if (s->transpose() == 0)
        s->setTranspose(t);
    if (s->bpmSpeed() == 0)
        s->setBpmSpeed(sp);
}

// video / MP3 / YouTube start at this key: the queue entry's own, else the remembered one
int MainWindow::rememberedKey()
{
    int t = playingSong.transpose();
    if (t == 0 && db)
        db->songPrefs(playingSong.songType(), playingSong.path(), &t, nullptr);
    return qBound(-12, t, 12);
}

// the key / speed just changed while the song plays: remembered for the next time it is queued
void MainWindow::rememberPlayingKey(int transpose)
{
    if (db && !playingSong.path().isEmpty())
        db->rememberSongKey(playingSong.songType(), playingSong.path(), transpose);
}

void MainWindow::rememberPlayingSpeed(int bpmSpeed)
{
    if (db && !playingSong.path().isEmpty())
        db->rememberSongSpeed(playingSong.songType(), playingSong.path(), bpmSpeed);
}

// the bar: the song line, play / pause, key, drum hold (MIDI songs only), the AI ring
void MainWindow::updateBarStatus()
{
    if (!btnPlayPause)
        return;
    if (btnQueue) {
        const QString label = tr("คิวเพลง (%1)").arg(playlist.size());
        if (btnQueue->text() != label) {
            btnQueue->setText(label);
            fitControlBar();
        }
    }
    const bool running = songIsRunning();
    const char *playIcon = running ? "pause" : "play";
    btnPlayPause->setIconFn(BarIcons::byName(playIcon), BarIcons::colorOf(QString::fromLatin1(playIcon)));
    const QString pl = running ? tr("พัก") : tr("เล่น");
    if (btnPlayPause->text() != pl)
        btnPlayPause->setText(pl);

    int key = player->transpose();
    if (videoActive)
        key = videoPitch;
#ifdef KM_HAVE_PROCLOOP
    if (ytActive && ytAudio)
        key = ytAudio->pitch();
#endif
    keyControl->setValue(key);
    if (tempoControl)
        // the speed just given (the sequencer takes it a moment later, at its next step)
        tempoControl->setValue((ytActive || videoActive || !songLoaded()) ? 0 : playingSong.bpmSpeed());

    // drum hold: any MIDI song while it plays (medley or not); always clickable (it says why not)

    QString title, meta;
    if (isSongPlaying() && !playingSong.name().isEmpty()) {
        title = playingSong.id().isEmpty() || playingSong.id() == "YT" || playingSong.id() == "IDLE"
                    ? playingSong.name()
                    : playingSong.id() + "  " + playingSong.name();
        if (!playingSong.artist().isEmpty())
            title += "  ·  " + playingSong.artist();
        if (idlePlaying)
            title = tr("[เพลงคลอ] ") + title;
        const QString type = ytActive ? QString("YouTube") : playingSong.songType();
        meta = idlePlaying ? (tr("เพลงคลออัตโนมัติ · ") + type) : type;
        if (playingIndex + 1 >= 0 && playingIndex + 1 < playlist.size())
            meta += "   " + tr("ถัดไป: %1").arg(playlist[playingIndex + 1]->name());
    } else {
        title = tr("พร้อมเล่น · พิมพ์รหัสหรือชื่อเพลง แล้วกด Enter");
        if (!playlist.isEmpty())
            meta = tr("ในคิว %1 เพลง").arg(playlist.size());
        else if (settings->value("IdleMusic/On", false).toBool())
            meta = tr("เพลงคลออัตโนมัติ: เปิด");
    }
    if (isShopLocked()) {
        meta = meta.isEmpty() ? tr("🔒 ล็อกหน้าจอร้าน") : (meta + tr("   🔒 ล็อกหน้าจอร้าน"));
    }
    // nothing playing: the hint is the thing to read, bright and larger (seen from the singer's seat)
    const bool hint = !(isSongPlaying() && !playingSong.name().isEmpty());
    if (barTitle->property("hint").toBool() != hint || !barTitle->property("hint").isValid()) {
        barTitle->setProperty("hint", hint);
        barTitle->setStyleSheet(hint ? "color: #ffe46b; background: transparent;" : "color: #f5f6fa; background: transparent;");
        QFont f = barTitle->font();
        f.setPointSizeF((hint ? 13.0 : 10.5) * BarButton::scale());
        barTitle->setFont(f);
        QTimer::singleShot(0, this, [this]() { fitControlBar(); });    // the bar's height follows
    }
    if (hint)
        title = tr("กดค้นหาเพลง หรือ YouTube แล้วเลือกเพิ่มเข้าคิว  ·  F1 = คู่มือ");
    const QString shown = barTitle->fontMetrics().elidedText(title, Qt::ElideRight, qMax(80, barTitle->width()));
    if (barTitle->text() != shown)
        barTitle->setText(shown);
    if (barMeta->text() != meta)
        barMeta->setText(meta);

    updateCutButton();
}

void MainWindow::setVideoAudioVolume()
{
    if (videoAudioTempo) {
        const float v = float(fadeGain) * (float(effectiveVolume()) / 100.0f);
        BASS_ChannelSetAttribute(videoAudioTempo, BASS_ATTRIB_VOL, v);
    }
}

void MainWindow::changeVideoKey(int step)
{
    if (videoAudioTempo) {
        videoPitch = qBound(-12, videoPitch + step, 12);
        BASS_ChannelSetAttribute(videoAudioTempo, BASS_ATTRIB_TEMPO_PITCH, float(videoPitch));
        playingSong.setTranspose(videoPitch);
        rememberPlayingKey(videoPitch);
        ui->detail->setDetail(tr("คีย์เพลง "), videoPitch > 0 ? "+" + QString::number(videoPitch) : QString::number(videoPitch));
        ui->detail->show();
        detailTimer->start(3000);
    }
}

qint64 MainWindow::videoAudioPositionMs()
{
    if (!videoAudioTempo)
        return 0;
    QWORD pos = BASS_Mixer_ChannelGetPosition(videoAudioTempo, BASS_POS_BYTE);
    return qint64(BASS_ChannelBytes2Seconds(videoAudioTempo, pos) * 1000);
}
