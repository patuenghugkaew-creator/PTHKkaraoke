// MainWindow: Volume, YouTube audio / AI vocal cut, fades, song endings and transitions
#include "MainWindow_p.h"
#include "Midi/FaderTaper.h"
#include "Widgets/EdgeQuickPanel.h"
#include <QWidgetAction>

int MainWindow::effectiveVolume() const
{
    if (!ui->sliderVolume->isEnabled())
        return 0;
    const double idleScale = idlePlaying
        ? qBound(0.10, settings->value("IdleMusic/VolumePct", 45).toInt() / 100.0, 1.0)
        : 1.0;
    return qRound(ui->sliderVolume->value() * fadeGain * idleScale);
}

// every player at once: whichever is playing follows the volume slider and the fade
void MainWindow::applyVolume()
{
    const int v = effectiveVolume();
    const double idleScale = idlePlaying
        ? qBound(0.10, settings->value("IdleMusic/VolumePct", 45).toInt() / 100.0, 1.0)
        : 1.0;
    // MIDI: the slider volume only when it changes (it also goes to the MIDI out ports);
    // the fade itself only to the built-in synth, many times a second
    const int base = ui->sliderVolume->isEnabled() ? ui->sliderVolume->value() : 0;
    if (base != midiBaseVolume) {
        midiBaseVolume = base;
        player->setVolume(base);
    }
    player->setFadeGain(float(fadeGain * idleScale));
    videoPlayer->setVolume(videoAudioTempo ? 0 : v);
    setVideoAudioVolume();
#ifdef PTHK_WEBENGINE
    if (ytPlayer && !ytSwapFading)
        ytPlayer->setVolume(ytAudioLive() ? 100 : v);
#endif
#ifdef KM_HAVE_PROCLOOP
    if (ytAudio && ytAudio->running() && !ytSwapFading) {
        const float ytVol = float(fadeGain) * (float(v) / 100.0f);
        ytAudio->fadeVolume(ytVol, 0);
    }
#endif
    setMp3Volume();

    // the song level meter takes back out what the volume did to the song before the mixer
    // (video / MP3 / YouTube are turned down on their own channel; MIDI after the meter)
    float src = 1.0f;
    if (ytAudioLive() || videoAudioTempo)
        src = float(fadeGain) * (float(v) / 100.0f);
    else if (mp3Stream)
        src = float(v) / 100.0f;
    SongLevel::get().setSourceGain(src);
}

bool MainWindow::ytAudioLive() const
{
#ifdef KM_HAVE_PROCLOOP
    return ytAudio && ytAudio->running();
#else
    return false;
#endif
}

// YouTube sound into the main mixer: once the clip plays, find the browser's audio process and
// capture it (the browser itself is turned down to inaudible; see YtAudio.h)
void MainWindow::updateYtAudio()
{
#ifdef KM_HAVE_PROCLOOP
    const bool wasLive = ytAudioLive();
    if (ytAudioLive()) {
        if (ytAudio->takeTooLoud() || !ytQuietClock.isValid() || ytQuietClock.elapsed() > 1000) {
            ytQuietClock.start();
            ytAudio->keepQuiet();               // also a new audio session of the next clip
        }
    } else if (!ytAudioTry.isValid() || ytAudioTry.elapsed() > 2000) {
        ytAudioTry.start();
        MidiSynthesizer *synth = player->midiSynthesizer();
        const DWORD mixer = synth->isOpened() ? synth->mainMixerHandle() : 0;
        const DWORD pid = ProcessLoopback::findAudioChild(GetCurrentProcessId());
        if (pid && mixer) {
            if (!aiEngine)
                aiEngine = PTHKCore::createAiVocalEngine(QFileInfo(YtTools::toolsDir()).absolutePath() + "/models");
            if (!ytAudio) {
                ytAudio = new YtAudio(aiEngine);
                if (ytActive)
                    ytAudio->setPitch(rememberedKey());     // the song's key (queue or remembered)
            }
            applyYtVocalCut();
            if (!ytAudio->start(mixer, pid)) {
                ytAudio->stop();
                if (!ytAudioWarned) {
                    ytAudioWarned = true;
                    ui->detail->setDetail(tr("YouTube "), tr("เสียงไม่ผ่านมิกเซอร์ในเครื่องนี้"));
                    ui->detail->show();
                    detailTimer->start(4000);
                }
            }
        } else if (pid) {
            ProcessLoopback::setSessionVolume(pid, 1.0f);   // no mixer: the browser is heard directly
        }
    }
    if (ytAudioLive() != wasLive)
        applyVolume();      // player at full level while the mixer has the sound, else back to the slider
#endif
}

// the vocal cut key / button and the settings. The AI needs ~6 s of sound before its first result, so
// once it was switched on it keeps running (the cut key then only changes the vocal / music levels,
// at once); until then, and in fast mode, YouTube plays without delay.
void MainWindow::applyYtVocalCut()
{
#ifdef KM_HAVE_PROCLOOP
    if (!ytAudio)
        return;
    // idle music keeps its singer (IdleMusic/KeepVocal) unless the operator pressed the cut during it
    const bool keepVocal = keepIdleVocal();
    const bool cut = ui->chMix->isMuteVoice() && !keepVocal;
    // while the copy for the AI downloads, the online song is not cut (it is, with the AI, from the copy)
    const bool ai = settings->value("YtCutAi", false).toBool() && !ytFetchOnline && !keepVocal && !ytAiOffSong;
    AiVocalEngine::setDevicePreference(settings->value("YtAiDevice", 0).toInt());
    if (ai)
        aiEngine->selectModel(PerfMode::aiModel(settings->value("YtAiModel", "light").toString()));
    ytAudio->setLevels(settings->value("YtVocalLevel", 0).toInt() / 100.0f,
                       settings->value("YtMusicLevel", 100).toInt() / 100.0f);
    const bool wasLatched = ytAiLatched;
    const bool preStart = settings->value("YtAiPreStart", true).toBool();
    if (!ai)
        ytAiLatched = false;
    else if (cut || preStart)
        ytAiLatched = true;
    if (ai && ytAiLatched && !wasLatched && aiEngine && aiEngine->ready()) {
        // First switch-on in this song: picture holds and sound is silent until the AI's
        // first result (one AI delay), then both continue from the same point.
        ui->detail->setDetail(tr("AI ตัดเสียงร้อง"),
                              tr("กำลังเตรียม รอประมาณ %1 วินาที").arg(aiEngine->delaySeconds(), 0, 'f', 0));
        ui->detail->show();
        detailTimer->start(int(aiEngine->delaySeconds() * 1000));
    }
    ytAudio->setVocalCut(cut && !ytFetchOnline);
    ytAudio->setAiMode(ai && ytAiLatched);
    if (!(ai && ytAiLatched))
        delayedFrames.clear();
    songLevelCutChanged();
#endif
}

// The cut button's arrow: the levels used while the vocal is cut (YouTube / video / MP3), changed
// as the song plays, without going into the settings dialog (owner 2026-12-12: "too deep")
void MainWindow::showVocalLevelPopup(QWidget *anchor)
{
    QMenu m(this);
    QWidget *box = new QWidget(&m);
    QGridLayout *g = new QGridLayout(box);
    g->setContentsMargins(14, 10, 14, 6);
    g->setHorizontalSpacing(10);

    QLabel *title = new QLabel(tr("ระดับเสียงตอนตัดเสียงร้อง"), box);
    QFont f = title->font();
    f.setBold(true);
    title->setFont(f);
    g->addWidget(title, 0, 0, 1, 3);

    auto row = [&](int r, const QString &name, const char *key, int def, int max) {
        QSlider *s = new QSlider(Qt::Horizontal, box);
        s->setRange(0, max);
        s->setPageStep(10);
        s->setValue(qBound(0, settings->value(key, def).toInt(), max));
        s->setMinimumWidth(220);
        QLabel *v = new QLabel(QString::number(s->value()) + "%", box);
        v->setMinimumWidth(v->fontMetrics().horizontalAdvance("200%"));
        v->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        g->addWidget(new QLabel(name, box), r, 0);
        g->addWidget(s, r, 1);
        g->addWidget(v, r, 2);
        connect(s, &QSlider::valueChanged, &m, [this, v, key](int x) {
            v->setText(QString::number(x) + "%");
            settings->setValue(key, x);
#ifdef KM_HAVE_PROCLOOP
            applyYtVocalCut();
#endif
            applyVideoVocalCut();               // heard at once in the playing song
        });
        return s;
    };
    QSlider *voc = row(1, tr("เสียงร้อง"), "YtVocalLevel", 0, 100);
    voc->setToolTip(tr("0% = ตัดเสียงร้องหมด  ·  เลื่อนขึ้นเพื่อเหลือเสียงร้องไว้เป็นไกด์"));
    QSlider *mus = row(2, tr("ดนตรี"), "YtMusicLevel", 100, 200);
    mus->setToolTip(tr("ดนตรีหลังตัดเสียงร้องมักเบาลง เลื่อนเกิน 100% เพื่อเร่งให้ดังเท่าเดิม (แนะนำ 120-140%)"));

    QLabel *hint = new QLabel(ui->chMix->isMuteVoice()
        ? tr("ใช้กับเพลง YouTube / วิดีโอ / MP3 (เพลง MIDI ปิดเสียงร้องนำทั้งหมด)")
        : tr("ตอนนี้ยังไม่ได้ตัดเสียงร้อง: กดปุ่ม \"ตัดเสียงร้อง\" ก่อนจึงจะได้ยินผล"), box);
    hint->setStyleSheet("color: gray;");
    hint->setWordWrap(true);
    g->addWidget(hint, 3, 0, 1, 3);

    QWidgetAction *wa = new QWidgetAction(&m);
    wa->setDefaultWidget(box);
    m.addAction(wa);
    m.addSeparator();
    QAction *more = m.addAction(tr("ตั้งค่าตัดเสียงร้องทั้งหมด (วิธีตัด / รุ่น AI)..."));
    connect(more, &QAction::triggered, this, [this]() {
        QTimer::singleShot(0, this, [this]() { showYtVocalDialog(); });
    });

    // above the button (the bar is at the bottom of the screen)
    const QSize sz = m.sizeHint();
    QPoint at = anchor->mapToGlobal(QPoint(anchor->width() - sz.width(), -sz.height()));
    if (at.x() < 0)
        at.setX(anchor->mapToGlobal(QPoint(0, 0)).x());
    voc->setFocus();
    m.exec(at);
}

void MainWindow::showYtVocalDialog()
{
    QDialog dlg(dialogParent());
    dlg.setWindowTitle(tr("ตัดเสียงร้อง YouTube"));
    dlg.setMinimumWidth(460);



    QRadioButton *rFast = new QRadioButton(tr("เร็ว (แนะนำ) - เริ่มเล่นและตัดเสียงร้องทันทีตั้งแต่วินาทีแรก ไม่ค้าง เครื่องเบา"), &dlg);
    QRadioButton *rAi = new QRadioButton(tr("AI ไฮบริด - เริ่มด้วยโหมดเร็ว 6 วินาทีแรก แล้วสลับเป็น AI แยกเสียงร้องสะอาด"), &dlg);
    (settings->value("YtCutAi", false).toBool() ? rAi : rFast)->setChecked(true);

    QComboBox *model = new QComboBox(&dlg);
    int n = 0;
    const AiVocalEngine::ModelInfo *mi = AiVocalEngine::models(&n);
    const QString cur = settings->value("YtAiModel", "light").toString();
    for (int i = 0; i < n; i++) {
        model->addItem(QString::fromUtf8(mi[i].nameTh), QString(mi[i].key));
        if (cur == mi[i].key)
            model->setCurrentIndex(i);
    }

    auto slider = [&dlg](int v) {
        QSlider *s = new QSlider(Qt::Horizontal, &dlg);
        s->setRange(0, 100);
        s->setValue(v);
        return s;
    };
    QSlider *voc = slider(settings->value("YtVocalLevel", 0).toInt());
    QSlider *mus = slider(settings->value("YtMusicLevel", 100).toInt());
    mus->setRange(0, 200);              // music alone is quieter than the full song: allow a boost
    mus->setValue(settings->value("YtMusicLevel", 100).toInt());
    mus->setToolTip(tr("ดนตรีหลังตัดเสียงร้องมักเบาลง เลื่อนเกิน 100% เพื่อเร่งให้ดังเท่าเดิม (แนะนำ 120-140%)"));
    QLabel *vocL = new QLabel(&dlg), *musL = new QLabel(&dlg);
    auto showLevels = [=]() {
        vocL->setText(QString::number(voc->value()) + "%");
        musL->setText(QString::number(mus->value()) + "%");
    };
    showLevels();
    QCheckBox *delayPic = new QCheckBox(tr("หน่วงภาพให้ตรงกับเสียง (โหมด AI)"), &dlg);
    delayPic->setChecked(settings->value("YtDelayPicture", true).toBool());
    QCheckBox *preStart = new QCheckBox(tr("เตรียม AI ตั้งแต่เริ่มเพลง (รอครั้งเดียวตอนต้นเพลง กดตัดเสียงร้องแล้วได้ทันที)"), &dlg);
    preStart->setToolTip(tr("ติ๊ก: AI เริ่มทำงานตั้งแต่เพลง YouTube เริ่ม ภาพรอ 5-6 วินาทีตอนต้นเพลงแทนกลางเพลง\n"
                            "การ์ดจอ/CPU จะทำงานตลอดทุกเพลง YouTube แม้ไม่ได้กดตัดเสียงร้อง\n"
                            "ไม่ติ๊ก: AI เริ่มเมื่อกดตัดเสียงร้องครั้งแรก (ภาพรอตอนนั้น)"));
    preStart->setChecked(settings->value("YtAiPreStart", true).toBool());
    QLabel *status = new QLabel(&dlg);
    status->setWordWrap(true);
    status->setStyleSheet("color: gray;");

    // changes apply at once, so they can be heard while the song plays
    auto apply = [=]() {
        settings->setValue("YtCutAi", rAi->isChecked());
        settings->setValue("YtAiModel", model->currentData().toString());
        settings->setValue("YtVocalLevel", voc->value());
        settings->setValue("YtMusicLevel", mus->value());
        settings->setValue("YtDelayPicture", delayPic->isChecked());
        settings->setValue("YtAiPreStart", preStart->isChecked());
        showLevels();
        applyYtVocalCut();
        applyVideoVocalCut();           // the same levels / model for video songs
    };
    for (QRadioButton *r : { rAi, rFast })
        connect(r, &QRadioButton::toggled, &dlg, apply);
    connect(model, QOverload<int>::of(&QComboBox::currentIndexChanged), &dlg, apply);
    connect(voc, &QSlider::valueChanged, &dlg, apply);
    connect(mus, &QSlider::valueChanged, &dlg, apply);
    connect(delayPic, &QCheckBox::toggled, &dlg, apply);
    connect(preStart, &QCheckBox::toggled, &dlg, apply);

    auto refresh = [=]() {
        QString t;
        if (!aiEngine || !ytAudio) {
            t = tr("เริ่มทำงานเมื่อเล่นเพลง YouTube");
        } else {
            t = tr("AI: ") + aiEngine->statusText();
            const double d = ytAudio->delaySeconds();
            if (d > 0)
                t += "\n" + tr("ภาพและเสียงช้ากว่าต้นฉบับ %1 วินาที").arg(d, 0, 'f', 1);
        }
        t += "\n" + tr("เปิด / ปิดการตัดเสียงร้อง: ปุ่ม \"ตัดเสียงร้อง\" หรือปุ่ม *  (ตอนนี้: %1)")
                 .arg(ui->chMix->isMuteVoice() ? tr("ตัดอยู่") : tr("ไม่ได้ตัด"));
        status->setText(t);
    };
    QTimer *tick = new QTimer(&dlg);
    connect(tick, &QTimer::timeout, &dlg, refresh);
    tick->start(500);
    refresh();

    QFormLayout *form = new QFormLayout();


    form->addRow(tr("วิธีตัด:"), rFast);
    form->addRow(QString(), rAi);
    form->addRow(tr("รุ่น AI:"), model);
    if (PerfMode::level() >= PerfMode::Save) {
        QLabel *perf = new QLabel(tr("โหมดเครื่อง \"%1\": ใช้ AI รุ่นเบาเสมอ (เปลี่ยนได้ที่ ตั้งค่า › คุณภาพเสียง › โหมดเครื่อง)")
                                      .arg(PerfMode::name(PerfMode::level())), &dlg);
        perf->setWordWrap(true);
        perf->setStyleSheet("color: gray;");
        form->addRow(QString(), perf);
    }

    QComboBox *aiDev = new QComboBox(&dlg);
    aiDev->addItem(tr("อัตโนมัติ (แนะนำ - ใช้การ์ดจอถ้าเร็วกว่า)"), 0);
    aiDev->addItem(tr("CPU (ช้า - รุ่น hq อาจตามไม่ทัน)"), 1);
    aiDev->addItem(tr("การ์ดจอ (เร็ว ภาพไม่กระตุก)"), 2);
    aiDev->setCurrentIndex(qBound(0, settings->value("YtAiDevice", 0).toInt(), 2));
    connect(aiDev, QOverload<int>::of(&QComboBox::currentIndexChanged), &dlg, [this, aiDev]() {
        const int pref = aiDev->currentData().toInt();
        settings->setValue("YtAiDevice", pref);
        AiVocalEngine::setDevicePreference(pref);
        if (aiEngine)
            aiEngine->reloadModel();
    });
    form->addRow(tr("ประมวลผล AI ด้วย:"), aiDev);

    QComboBox *vqCombo = new QComboBox(&dlg);
    vqCombo->addItem(tr("720p HD (แนะนำ - คมชัด ลื่นไหล)"), "hd720");
    vqCombo->addItem(tr("1080p Full HD (คมชัดสูงสุด)"), "hd1080");
    vqCombo->addItem(tr("480p (ประหยัดเน็ต / เครื่องสเปคต่ำ)"), "large");
    vqCombo->addItem(tr("360p (เน็ตช้ามาก)"), "medium");
    const QString curVq = settings->value("YtVideoQuality", "hd720").toString();
    for (int i = 0; i < vqCombo->count(); i++) {
        if (vqCombo->itemData(i).toString() == curVq)
            vqCombo->setCurrentIndex(i);
    }
    connect(vqCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), &dlg, [this, vqCombo]() {
        settings->setValue("YtVideoQuality", vqCombo->currentData().toString());
    });
    form->addRow(tr("ความละเอียดภาพ YouTube:"), vqCombo);

    // YouTube picture drawn by the CPU: the AI (DirectML) keeps the only GPU busy for
    // ~0.3 s at a time; with a GPU-drawn player every picture copy had to wait for it.
    QCheckBox *swVideo = new QCheckBox(tr("วาดภาพ YouTube ด้วย CPU (ภาพไม่กระตุกตอนใช้ AI) — มีผลเมื่อเปิดโปรแกรมใหม่"), &dlg);
    swVideo->setChecked(settings->value("YtSoftwareVideo", true).toBool());
    connect(swVideo, &QCheckBox::toggled, &dlg, [this](bool on) { settings->setValue("YtSoftwareVideo", on); });
    form->addRow(QString(), swVideo);

    QHBoxLayout *presetRow = new QHBoxLayout();
    for (int cutPct : { 0, 25, 50, 75, 100 }) {
        QPushButton *pb = new QPushButton(QString::number(cutPct) + "%", &dlg);
        pb->setToolTip(tr("ตัดเสียงร้อง %1% (เหลือเสียงร้อง %2%)").arg(cutPct).arg(100 - cutPct));
        connect(pb, &QPushButton::clicked, &dlg, [voc, cutPct]() {
            voc->setValue(100 - cutPct);
        });
        presetRow->addWidget(pb);
    }
    form->addRow(tr("ปุ่มลัดสัดส่วนตัดเสียงร้อง:"), presetRow);
    QHBoxLayout *hv = new QHBoxLayout();
    hv->addWidget(voc, 1);
    hv->addWidget(vocL);
    form->addRow(tr("เสียงร้อง (ตอนตัด):"), hv);
    QHBoxLayout *hm = new QHBoxLayout();
    hm->addWidget(mus, 1);
    hm->addWidget(musL);
    form->addRow(tr("ดนตรี:"), hm);
    form->addRow(delayPic);
    form->addRow(preStart);
    QCheckBox *dlFirst = new QCheckBox(tr("โหมด AI: โหลดเพลง YouTube ลงเครื่องระหว่างเล่น แล้วตัดเสียงร้องด้วย AI จากไฟล์ (ภาพไม่ต้องรอ ไม่กระตุก ครั้งต่อไปเล่นจากเครื่องทันที)"), &dlg);
    dlFirst->setChecked(settings->value("YtDownloadFirst", true).toBool());
    connect(dlFirst, &QCheckBox::toggled, &dlg, [this](bool on) { settings->setValue("YtDownloadFirst", on); });
    form->addRow(dlFirst);

    QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    QVBoxLayout *v = new QVBoxLayout(&dlg);
    v->addLayout(form);
    v->addWidget(status);
    v->addWidget(bb);
    dlg.exec();
    setFocus();
}

void MainWindow::changeYtKey(int step)
{
#ifdef KM_HAVE_PROCLOOP
    if (ytAudioLive()) {
        ytAudio->setPitch(qBound(-12, ytAudio->pitch() + step, 12));
        const int k = ytAudio->pitch();
        playingSong.setTranspose(k);
        rememberPlayingKey(k);
        ui->detail->setDetail(tr("คีย์เพลง "), k > 0 ? "+" + QString::number(k) : QString::number(k));
        ui->detail->show();
        detailTimer->start(3000);
        return;
    }
#endif
    Q_UNUSED(step);
    ui->detail->setDetail(tr("คีย์เพลง "), tr("YouTube เปลี่ยนคีย์ไม่ได้ในเครื่องนี้"));
    ui->detail->show();
    detailTimer->start(3000);
}

void MainWindow::startFade(double to, int ms, std::function<void()> done)
{
    fadeTimer->stop();
    if (ms <= 0) {
        fadeGain = to;
        applyVolume();
        if (done)
            done();
        return;
    }
    fadeFrom = fadeGain;
    fadeTo = to;
    fadeMs = ms;
    fadeDone = done;
    fadeClock.start();
    fadeTimer->start();
}

void MainWindow::loadTransitionSettings()
{
    fadeInMs = settings->value("TransitionFadeInMs", 0).toInt();
    fadeOutMs = settings->value("TransitionFadeOutMs", 2000).toInt();
    endAfterLyrics = settings->value("TransitionEndAfterLyrics", true).toBool();
    endAfterLyricsSec = settings->value("TransitionEndAfterLyricsSec", 2).toInt();
    audioSoundMode = qBound(0, settings->value("AudioSoundMode", 1).toInt(), 2);
    audioTarget = qBound(-18.0, settings->value("AudioTargetLUFS", -14.0).toDouble(), -10.0);
    songLevelOn = settings->value("SongLevelOn", true).toBool();
    // "SongLevelOut": the loudness at the output (main volume at 0 dB). The old "SongLevelTarget" (-16)
    // was taken before the console's -6 dB headroom, so songs came out near -22 LUFS: far quieter than a
    // normal music player (Thai releases are about -8 to -10 LUFS). Owner 2026-12-05: "เสียงเบา".
    songLevelTarget = qBound(-30.0, settings->value("SongLevelOut", -10.0).toDouble(), -8.0);
}

// ---- Same loudness for every song (see Midi/SongLevel.h) ----------------------------------------
// Each song gets one steady gain: target - its loudness (at most +6 / -12 dB), plus the operator's
// own dB for it (Alt + Up / Down). The loudness comes from the database (measured before), from its
// file (video / MP3, measured in the background when queued), or - the first time a MIDI / YouTube
// song plays - from its first ~10 s of music; the whole song's reading is then remembered.

double MainWindow::autoLevelDbFor(double lufs) const
{
    // down to -24 dB: MIDI songs through several loud soundfonts measured up to +7 LUFS (23 dB over
    // the -16 target); -12 left them so hot that the output clipped
    // + the -6 dB output headroom (FaderTaper::kOutputHeadroom) so the target is what comes out;
    // up to +12 dB for quiet songs (the master limiter keeps the peaks under -1 dBFS)
    const double headroomDb = -20.0 * std::log10(double(FaderTaper::kOutputHeadroom));
    return qBound(-24.0, songLevelTarget + headroomDb - lufs, 12.0);
}

void MainWindow::setAudioSoundMode(int mode)
{
    audioSoundMode = qBound(0, mode, 2);
    settings->setValue("AudioSoundMode", audioSoundMode);
    if (audioMeter) audioMeter->setEqBypass(audioSoundMode != 2);
    if (audioSongLevel) applySongLevelGain(250);
    uiLog(QString("audio mode %1, target %2 LUFS").arg(audioSoundMode).arg(audioTarget));
}

void MainWindow::applySongLevelGain(double glideMs)
{
    double gain = songLevelOn ? levelAutoDb : 0.0;
    if (audioSongLevel && audioSoundMode == 0)
        gain = -20.0 * std::log10(double(FaderTaper::kOutputHeadroom));
    if (audioSongLevel && audioSoundMode == 1)
        gain = std::isfinite(levelMeasured) ? qBound(-24.0, audioTarget - levelMeasured
            - 20.0 * std::log10(double(FaderTaper::kOutputHeadroom)), 12.0) : 0.0;
    SongLevel::get().setGainDb(gain + levelOffsetDb, glideMs);
}

// The vocal cut takes the singer's share out: the karaoke sound is a few dB quieter than the song.
// The loudness from the database / file is the whole song's, so with the cut heard it is only a first
// guess (kCutDropDb under it) and the sound heard is measured instead. A YouTube song went from the
// online song (not cut, its gain from a quiet 10 s intro: +12 dB) to its copy with the AI cut at the
// file's whole-song level (+2 dB): ~10 dB quieter at once (owner 2026-12-12: "เสียงจะเบาลงมาก").
static constexpr double kCutDropDb = 3.0;

bool MainWindow::songLevelCutHeard() const
{
    if (!audioSongLevel || !ui->chMix->isMuteVoice() || keepIdleVocal())
        return false;
    return levelType != "YOUTUBE" || !ytFetchOnline;   // online while its copy downloads: not cut
}

double MainWindow::heardToLevel(double lufs) const
{
    if (!levelCut)
        return lufs;
    // the meter hears the music level of the cut (0-200%): that stays the operator's choice
    const double music = qBound(0.05, settings->value("YtMusicLevel", 100).toInt() / 100.0, 2.0);
    return lufs - 20.0 * std::log10(music);
}

// The cut switched on / off during an audio song: a first guess at once, then measured again.
void MainWindow::songLevelCutChanged()
{
    if (levelPath.isEmpty() || !audioSongLevel)
        return;
    if (levelSong != playingSong.songType() + "|" + playingSong.path())
        return;                                 // a new song is being set up (startSongLevel follows)
    const bool cut = songLevelCutHeard();
    if (cut == levelCut)
        return;
    levelCut = levelCutSeen = cut;
    double whole = std::nan(""), own = 0.0;
    if (db)
        db->songLevel(levelType, levelPath, &whole, &own);
    double guess;
    if (!std::isnan(whole))
        guess = cut ? whole - kCutDropDb : whole;
    else if (std::isfinite(levelMeasured))
        guess = cut ? levelMeasured - kCutDropDb : levelMeasured + kCutDropDb;
    else
        return;
    levelKnown = !cut && !std::isnan(whole);
    levelAdjusted = false;
    levelRefines = 0;
    levelAutoDb = autoLevelDbFor(levelMeasured = guess);
    SongLevel::get().restartMeasure();
    applySongLevelGain(1500);
    if (!levelKnown && songLevelTimer)
        songLevelTimer->start();
    uiLog(QString("song level: vocal cut %1 -> %2 LUFS for now%3").arg(cut ? "on" : "off")
              .arg(guess, 0, 'f', 1).arg(levelKnown ? "" : ", measured as it plays"));
}

// With the cut heard and the AI stems of the whole song there, the cut sound's own loudness is read
// from them (in the background, ~1-3 s): the right gain from the start, not after a quiet intro.
// A music video read -21 LUFS in its first 10 s (+12 dB), then the song came in and the limiter
// pressed 9 dB for 30 s, then the gain fell 8.5 dB (2026-12-12).
void MainWindow::measureCutStems()
{
    if (levelPath.isEmpty() || !levelCut || !videoStemMixer || videoAudioFile.isEmpty())
        return;
    if (!AiStemMaker::hasStems(videoAudioFile))
        return;
    const QString stems = AiStemMaker::stemPath(videoAudioFile);
    const float music = qBound(0, settings->value("YtMusicLevel", 100).toInt(), 200) / 100.0f;
    const float vocal = qBound(0, settings->value("YtVocalLevel", 0).toInt(), 100) / 100.0f;
    const QString key = QString("%1|%2|%3").arg(stems).arg(music).arg(vocal);
    const QString type = levelType, path = levelPath;
    QPointer<MainWindow> self(this);
    auto apply = [self, type, path, key](double heard) {
        if (!self || heard <= -70.0)
            return;
        self->cutStemsLevel.insert(key, heard);
        if (type != self->levelType || path != self->levelPath || !self->levelCut || self->levelKnown)
            return;
        double l = -100.0, sec = 0.0;
        SongLevel::get().reading(&l, &sec);
        self->levelKnown = true;                // the whole song's cut sound: nothing to measure while it plays
        self->levelAutoDb = self->autoLevelDbFor(self->levelMeasured = self->heardToLevel(heard));
        self->applySongLevelGain(sec < 3.0 ? 500 : 4000);
        uiLog(QString("song level: vocal cut sound from the AI stems: %1 LUFS heard -> %2 LUFS (at %3 s)")
                  .arg(heard, 0, 'f', 1).arg(self->levelMeasured, 0, 'f', 1).arg(sec, 0, 'f', 0));
    };
    if (cutStemsLevel.contains(key)) {
        apply(cutStemsLevel.value(key));
        return;
    }
    if (!levelPool) {
        levelPool = new QThreadPool(this);
        levelPool->setMaxThreadCount(1);
    }
    levelPool->start([apply, stems, music, vocal]() {
        const double v = SongLevel::measureStems(stems, music, vocal);
        QMetaObject::invokeMethod(qApp, [apply, v]() { apply(v); }, Qt::QueuedConnection);
    });
}

void MainWindow::startSongLevel(bool carryOn)
{
    // carryOn (a YouTube song going on from its copy): the online song's level, as it was when the
    // copy took over. The gain glides from there to the copy's own over 8 s, so the switch itself
    // has no step (the copy started at "a video's usual level", a few dB away, right at the switch).
    double carryMeasured = levelMeasured;
    const double carryOffset = levelOffsetDb;
    if (carryOn && !levelKnown && !levelCut) {
        // the online song's whole reading so far, not only its first 10 s (often a quiet intro)
        double l = -100.0, sec = 0.0;
        SongLevel::get().reading(&l, &sec);
        if (sec >= 20.0 && l > -70.0)
            carryMeasured = l;
    }
    finishSongLevel();
    levelCarried = carryOn;
    levelType = playingSong.songType();
    levelMeasured = std::nan("");
    audioSongLevel = levelType == "YOUTUBE" || levelType == "VIDEO" || levelType == "MP3";
    player->midiSynthesizer()->setAudioSongFx(audioSongLevel);
    if (audioSongLevel)
        uiLog(QString("audio mode %1, target %2 LUFS, MIDI FX bypass").arg(audioSoundMode).arg(audioTarget));
    levelPath = playingSong.path();
    levelSong = levelType + "|" + levelPath;
    levelKnown = false;
    levelAdjusted = false;
    levelRefines = 0;
    levelCut = levelCutSeen = songLevelCutHeard();
    levelAutoDb = 0.0;
    levelOffsetDb = 0.0;
    double lufs = std::nan(""), own = 0.0;
    if (db)
        db->songLevel(levelType, levelPath, &lufs, &own);
    levelOffsetDb = own;
    if (carryOn && own == 0.0 && carryOffset != 0.0) {
        levelOffsetDb = carryOffset;            // the operator's dB for the online song: also the copy's
        if (db)
            db->rememberSongGain(levelType, levelPath, levelOffsetDb);
    }
    double typical = std::nan("");
    if (!std::isnan(lufs) && levelCut) {
        levelAutoDb = autoLevelDbFor(levelMeasured = lufs - kCutDropDb);   // the cut sound: measured as it plays
    } else if (!std::isnan(lufs)) {
        levelKnown = true;
        levelAutoDb = autoLevelDbFor(levelMeasured = lufs);
    } else if (carryOn && std::isfinite(carryMeasured)) {
        levelMeasured = carryMeasured - (levelCut ? kCutDropDb : 0.0);   // until the copy's own measure comes
        levelAutoDb = autoLevelDbFor(levelMeasured);
        if (levelType == "VIDEO" || levelType == "MP3")
            measureSongFile(&playingSong);      // (usually started when the copy was made)
    } else {
        if (levelType == "VIDEO" || levelType == "MP3")
            measureSongFile(&playingSong);      // ready in a moment (see onSongFileMeasured)
        // Not measured yet: start where songs of its kind usually are (MIDI through these soundfonts
        // ~ 0 LUFS = -16 dB), not at 0 dB - else it played 10 s far too loud, then dropped a lot.
        static const QStringList midiTypes = { "NCN", "EMK", "SIB", "HNK", "KAR" };
        if (db)
            typical = db->typicalLoudness(midiTypes.contains(levelType) ? midiTypes : QStringList{ levelType });
        if (!std::isnan(typical))
            levelAutoDb = autoLevelDbFor(levelMeasured = typical);
    }
    SongLevel::get().restartMeasure();
    applySongLevelGain(carryOn ? 8000 : 250);   // the glide starts from the gain playing now
    uiLog(QString("song level: %1%2 %3: %4 -> auto %5 dB (own %6 dB)")
          .arg(carryOn ? "(from the online song) " : "")
          .arg(levelType, levelPath)
          .arg(levelKnown ? QString("%1 LUFS").arg(lufs, 0, 'f', 1)
               : levelCut ? QString("vocal cut heard, %1 LUFS for now, measured as it plays").arg(levelMeasured, 0, 'f', 1)
               : std::isnan(typical) ? QString("not measured yet")
                                     : QString("not measured yet, starts as its kind (%1 LUFS)").arg(typical, 0, 'f', 1))
          .arg(levelAutoDb, 0, 'f', 1).arg(levelOffsetDb, 0, 'f', 1));

    if (!songLevelTimer) {
        songLevelTimer = new QTimer(this);
        songLevelTimer->setInterval(1000);
        connect(songLevelTimer, &QTimer::timeout, this, [this]() {
            if (levelPath.isEmpty() || levelKnown) {
                songLevelTimer->stop();
                return;
            }
            double l = -100.0, sec = 0.0;
            SongLevel::get().reading(&l, &sec);
            if (l <= -70.0)
                return;
            // Quieter than assumed: up by 3 dB at most each time (the first 10 s / 30 s are often a
            // quiet intro: a music video got +12 dB, then the song came in far too loud). Louder: at once.
            auto settle = [this](double m) {
                return audioSongLevel && std::isfinite(levelMeasured) && m < levelMeasured - 3.0
                       ? levelMeasured - 3.0 : m;
            };
            if (!levelAdjusted) {
                if (sec < 10.0)
                    return;
                // enough music heard: set the gain, softly
                levelAutoDb = autoLevelDbFor(levelMeasured = settle(heardToLevel(l)));
                levelAdjusted = true;
                // over 8 s: the song started at its kind's usual level, so this is a few dB at most,
                // too slow to hear as a change (2 s was heard as "loud, then it drops")
                applySongLevelGain(8000);
                if (!audioSongLevel)
                    songLevelTimer->stop();
                uiLog(QString("song level: first play, %1 LUFS after %2 s -> %3 dB%4")
                      .arg(l, 0, 'f', 1).arg(sec, 0, 'f', 0).arg(levelAutoDb, 0, 'f', 1)
                      .arg(levelCut ? " (vocal cut heard)" : ""));
                return;
            }
            // the song came in louder than its gain was set for (after an intro): down now, quickly
            const double heard = heardToLevel(l);
            if (heard > levelMeasured + 3.0) {
                levelAutoDb = autoLevelDbFor(levelMeasured = heard);
                applySongLevelGain(2000);
                uiLog(QString("song level: came in louder, %1 LUFS after %2 s -> %3 dB%4")
                      .arg(l, 0, 'f', 1).arg(sec, 0, 'f', 0).arg(levelAutoDb, 0, 'f', 1)
                      .arg(levelCut ? " (vocal cut heard)" : ""));
                return;
            }
            // audio songs: the first 10 s are often a quiet intro (a YouTube song read -20 LUFS there,
            // -13.5 over 35 s, and played 6 dB too loud): looked at again at 30 s and 60 s
            if (sec < (levelRefines == 0 ? 30.0 : 60.0))
                return;
            ++levelRefines;
            const double m = levelRefines >= 2 ? heard : settle(heard);
            if (std::fabs(m - levelMeasured) >= 1.0) {
                levelAutoDb = autoLevelDbFor(levelMeasured = m);
                applySongLevelGain(8000);
                uiLog(QString("song level: %1 LUFS after %2 s -> %3 dB%4")
                      .arg(l, 0, 'f', 1).arg(sec, 0, 'f', 0).arg(levelAutoDb, 0, 'f', 1)
                      .arg(levelCut ? " (vocal cut heard)" : ""));
            }
            if (levelRefines >= 2)
                songLevelTimer->stop();
        });
    }
    if (!levelKnown)
        songLevelTimer->start();
}

void MainWindow::finishSongLevel()
{
    if (levelPath.isEmpty())
        return;
    if (!levelKnown && !levelCutSeen && db) {   // (a cut sound is not the song's own loudness)
        double l = -100.0, sec = 0.0;
        SongLevel::get().reading(&l, &sec);
        if (sec >= 30.0 && l > -70.0) {         // most of a song: good enough to remember
            db->rememberSongLoudness(levelType, levelPath, l);
            uiLog(QString("song level: remembered %1 LUFS (%2 s) for %3").arg(l, 0, 'f', 1).arg(sec, 0, 'f', 0).arg(levelPath));
        }
    }
    levelPath.clear();
    levelType.clear();
    if (songLevelTimer)
        songLevelTimer->stop();
}

void MainWindow::changeSongLevel(double stepDb)
{
    if (levelPath.isEmpty() || !isSongPlaying())
        return;
    levelOffsetDb = qBound(-12.0, levelOffsetDb + stepDb, 12.0);
    applySongLevelGain(150);
    if (db)
        db->rememberSongGain(levelType, levelPath, levelOffsetDb);
    auto signedDb = [](double d) { return (d > 0 ? "+" : "") + QString::number(d, 'f', 0) + " dB"; };
    QString value = signedDb(levelOffsetDb);
    if ((audioSongLevel && audioSoundMode != 2 ? audioSoundMode == 1 : songLevelOn) && (levelKnown || levelAdjusted))
        value += tr("  • ปรับอัตโนมัติ %1").arg(signedDb(audioSongLevel && audioSoundMode == 1 ? SongLevel::get().gainDb() - levelOffsetDb : levelAutoDb));
    ui->detail->setDetail(tr("ความดังเพลงนี้"), value);
    ui->detail->show();
    detailTimer->start(3000);
}

void MainWindow::measureSongFile(Song *s)
{
    if (!s || !db)
        return;
    const QString type = s->songType();
    if (type != "VIDEO" && type != "MP3")
        return;
    double lufs = std::nan("");
    db->songLevel(type, s->path(), &lufs, nullptr);
    if (!std::isnan(lufs))
        return;                                 // measured before
    const QString key = type + '|' + s->path();
    if (levelMeasuring.contains(key))
        return;
    const QString file = isFullPath(s->path())
        ? s->path()
        : ((type == "VIDEO" ? db->videoPath() : db->mp3Path()) + s->path());
    if (!QFile::exists(file))
        return;
    levelMeasuring.insert(key);
    if (!levelPool) {
        levelPool = new QThreadPool(this);
        levelPool->setMaxThreadCount(1);        // one file at a time, in the background
    }
    QPointer<MainWindow> self(this);
    const QString path = s->path();
    levelPool->start([self, type, path, file]() {
        const double v = SongLevel::measureFile(file);
        QMetaObject::invokeMethod(qApp, [self, type, path, v]() {
            if (self)
                self->onSongFileMeasured(type, path, v);
        }, Qt::QueuedConnection);
    });
}

void MainWindow::onSongFileMeasured(const QString &type, const QString &path, double lufs)
{
    levelMeasuring.remove(type + '|' + path);
    if (lufs <= -70.0)
        return;                                 // not readable / silent: measured while it plays instead
    if (db)
        db->rememberSongLoudness(type, path, lufs);
    uiLog(QString("song level: file %1 measured %2 LUFS").arg(path).arg(lufs, 0, 'f', 1));
    if (type == levelType && path == levelPath && !levelKnown) {   // the song playing now
        if (levelCut) {                         // the whole song's: a guess until the cut sound is measured
            if (!levelAdjusted) {
                levelAutoDb = autoLevelDbFor(levelMeasured = lufs - kCutDropDb);
                applySongLevelGain(levelCarried ? 8000 : 1000);
            }
            return;
        }
        levelKnown = true;
        levelAutoDb = autoLevelDbFor(levelMeasured = lufs);
        applySongLevelGain(levelCarried ? 8000 : levelAdjusted ? 2000 : 1000);
    }
}

// ---- Sound pads ("แป้นเสียงเชียร์", see Midi/SoundPads.h) ---------------------------------------------
void MainWindow::ensureSoundPads()
{
    if (!soundPads) {
        soundPads = new SoundPads(player->midiSynthesizer(), this);
        // first use: the sound banks of karaoke programs on this computer (only searched once)
        QApplication::setOverrideCursor(Qt::WaitCursor);
        soundPads->autoFindRoots();
        QApplication::restoreOverrideCursor();
    }
}

void MainWindow::nextSoundBank()
{
    ensureSoundPads();
    if (soundPads->bankCount() <= 1) {
        ui->detail->setDetail(tr("ชุดเสียง"), tr("มีชุดเดียว (เพิ่มโฟลเดอร์ชุดเสียงได้ในตั้งค่าแป้นเสียง)"));
    } else {
        soundPads->nextBank();
        ui->detail->setDetail(tr("ชุดเสียง %1/%2").arg(soundPads->currentBank() + 1).arg(soundPads->bankCount()),
                              soundPads->bankName(soundPads->currentBank()));
        if (padsPanel)
            padsPanel->refresh();
    }
    ui->detail->show();
    detailTimer->start(2500);
}

void MainWindow::triggerSoundPad(int index)
{
    ensureSoundPads();
    QTimer::singleShot(0, this, [this, index]() {   // after trigger(): what was really played
        uiLog(QString("sound pad %1 [%2] %3: %4").arg(index + 1).arg(soundPads->bankName(soundPads->currentBank()))
              .arg(soundPads->label(index)).arg(soundPads->lastPlayed()));
    });
    if (soundPads->isEmpty(index)) {
        ui->detail->setDetail(tr("แป้นเสียง %1").arg(index + 1), tr("ยังไม่มีเสียง (คลิกขวา → แป้นเสียงเชียร์ → เพิ่มเสียงเอฟเฟกต์)"));
    } else if (!soundPads->trigger(index)) {
        const SoundPads::Pad p = soundPads->pad(index);
        const bool builtin = soundPads->currentBank() == 0 && p.file.isEmpty();
        ui->detail->setDetail(tr("แป้นเสียง %1").arg(index + 1),
                              builtin ? tr("เล่นไม่ได้: ยังไม่มีซาวด์ฟอนต์") : tr("เล่นไฟล์ไม่ได้: %1").arg(soundPads->label(index)));
    } else if (soundPads->wasStop()) {
        ui->detail->setDetail(tr("แป้นเสียง %1").arg(index + 1), tr("หยุด: %1").arg(soundPads->label(index)));
    } else {
        ui->detail->setDetail(tr("แป้นเสียง %1").arg(index + 1), soundPads->label(index));
    }
    ui->detail->show();
    detailTimer->start(1500);
}

void MainWindow::stopAllSoundPads()
{
    if (!soundPads)
        return;
    uiLog("sound pads: stop all");
    if (soundPads->stopAll()) {
        ui->detail->setDetail(tr("แป้นเสียง"), tr("หยุดทั้งหมด"));
        ui->detail->show();
        detailTimer->start(1500);
    }
}

void MainWindow::showSoundPadsPanel(bool show)
{
    settings->setValue("SoundPadsPanel", show);
    if (!show) {
        if (padsPanel) {
            settings->setValue("SoundPadsPanelGeometry", padsPanel->saveGeometry());
            padsPanel->hide();
        }
        return;
    }
    ensureSoundPads();
    if (!padsPanel) {
        padsPanel = new SoundPadsPanel(this, soundPads);
        padsPanel->onPad = [this](int i) { triggerSoundPad(i); };
        padsPanel->onSettings = [this]() { openSoundPadsSettings(); };
        padsPanel->onStopAll = [this]() { stopAllSoundPads(); };
        padsPanel->onAddSounds = [this]() { openSoundFxManager(); };
        padsPanel->onClosed = [this]() {
            settings->setValue("SoundPadsPanel", false);
            settings->setValue("SoundPadsPanelGeometry", padsPanel->saveGeometry());
        };
        if (!padsPanel->restoreGeometry(settings->value("SoundPadsPanelGeometry").toByteArray()))
            padsPanel->move(mapToGlobal(QPoint(width() - 360, 80)));
    }
    padsPanel->refresh();
    padsPanel->show();
}

// "เพิ่มเสียงเอฟเฟกต์": the shop's own sounds (Dialogs/SoundFxManager.h). Afterwards the pads play the
// bank that was being edited.
// "สร้างไดรฟ์พกพา": the program, its settings and the song libraries onto a USB / external drive
void MainWindow::openPortableDrive()
{
    if (!requireShopUnlock(tr("สร้างไดรฟ์พกพา")))
        return;
    if (db && db->isRunning()) {
        QMessageBox::information(dialogParent(), tr("สร้างไดรฟ์พกพา"), tr("รอให้ปรับปรุงฐานข้อมูลเพลงเสร็จก่อน"));
        return;
    }
    settings->sync();               // the drive gets the settings as they are now
    PortableDriveDialog dlg(dialogParent());
    dlg.exec();
    setFocus();
}

// "เสียงพิธีการ / เอฟเฟกต์" (Dialogs/EventSoundsDialog.h)
void MainWindow::openEventSounds()
{
    ensureSoundPads();
    EventSoundsDialog dlg(dialogParent(), soundPads);
    dlg.selectCategory(settings->value("EventSounds/Last").toString());
    dlg.exec();
    settings->setValue("EventSounds/Last", dlg.currentCategoryName());
    setFocus();
}

QString MainWindow::findEventSound(const QString &words)
{
    ensureSoundPads();
    if (!soundPads)
        return QString();
    const QString cached = eventSoundCache.value(words);
    if (!cached.isEmpty() && QFileInfo::exists(cached))
        return cached;
    const QStringList ws = words.toLower().split('|', QString::SkipEmptyParts);
    for (const QString &w : ws)             // the words in order: the first is the best
        for (const EventSoundsDialog::Cat &c : EventSoundsDialog::allCategories(soundPads))
            for (const QString &f : c.files)
                if (SoundPads::fileLabel(f).toLower().contains(w)) {
                    eventSoundCache.insert(words, f);
                    return f;
                }
    return QString();
}

bool MainWindow::playEventSoundWords(const QString &words, const QString &title)
{
    const QString f = findEventSound(words);
    if (f.isEmpty())
        return false;
    soundPads->preview(f);                  // pressed again while it plays = stop
    const bool on = !soundPads->previewPlaying().isEmpty();
    ui->detail->setDetail(title, on ? SoundPads::fileLabel(f) : tr("หยุด"));
    ui->detail->show();
    detailTimer->start(2000);
    return true;
}

// quick buttons at the right edge: mouse held at the edge, or a click / tap on the thin handle
void MainWindow::setupEdgePanel()
{
    if (edgePanel)
        return;
    edgePanel = new EdgeQuickPanel(this);
    using Item = EdgeQuickPanel::Item;
    QVector<Item> items;
    auto soundItem = [this](const QString &label, BarIcons::Fn icon, const QColor &col,
                            const QString &words) {
        Item it;
        it.label = label;
        it.icon = icon;
        it.color = col;
        it.run = [this, words, label]() {
            if (!playEventSoundWords(words, label))
                QTimer::singleShot(0, this, [this]() { openEventSounds(); });   // none on this PC: the window
        };
        it.refresh = [this, words](Item &x) {
            const QString f = soundPads ? eventSoundCache.value(words) : QString();
            x.lit = !f.isEmpty() && soundPads->previewPlaying() == f;
        };
        return it;
    };
    items << soundItem(tr("ปรบมือ"), EdgeIcons::clap, QColor(254, 202, 87), QString::fromUtf8("ปรบมือ"));
    items << soundItem(tr("เชียร์"), EdgeIcons::cheer, QColor(255, 126, 95),
                       QString::fromUtf8("เชียร์|โห่|กรี๊ด|นกหวีด"));
    {
        Item it;
        it.label = tr("พิธีการ");
        it.icon = BarIcons::fx;
        it.color = BarIcons::colorOf("fx");
        it.run = [this]() { QTimer::singleShot(0, this, [this]() { openEventSounds(); }); };
        items << it;
    }
    {
        Item up;
        up.label = tr("คีย์ +");
        up.icon = EdgeIcons::keyStep(true);
        up.color = BarIcons::colorOf("note");
        up.run = [this]() { changeSongKey(1); updateBarStatus(); };
        items << up;
        Item down = up;
        down.label = tr("คีย์ -");
        down.icon = EdgeIcons::keyStep(false);
        down.run = [this]() { changeSongKey(-1); updateBarStatus(); };
        items << down;
    }
    {
        Item it;
        it.color = BarIcons::colorOf("mic");
        it.run = [this]() { if (btnMuteVocal) btnMuteVocal->toggle(); };
        it.refresh = [this](Item &x) {
            const bool cut = btnMuteVocal && btnMuteVocal->isChecked();
            x.label = cut ? tr("เปิดร้อง") : tr("ตัดร้อง");
            x.icon = cut ? BarIcons::micOff : BarIcons::mic;
            x.lit = cut;
        };
        it.refresh(it);
        items << it;
    }
    {
        Item it;
        it.run = [this]() {
            if (isShopStrictLocked()) { notifyShopStrictLocked(tr("เล่น / พักเพลง")); return; }
            if (songIsRunning())
                pause();
            else
                on_btnPlay_clicked();
            updateBarStatus();
        };
        it.refresh = [this](Item &x) {
            const bool run = songIsRunning();
            x.label = run ? tr("พัก") : tr("เล่น");
            x.icon = run ? BarIcons::pause : BarIcons::play;
            x.color = BarIcons::colorOf(run ? "pause" : "play");
        };
        it.refresh(it);
        items << it;
    }
    {
        Item it;
        it.label = tr("ข้าม");
        it.icon = BarIcons::next;
        it.color = BarIcons::colorOf("next");
        it.run = [this]() {
            if (isShopStrictLocked()) { notifyShopStrictLocked(tr("ข้ามไปเพลงถัดไป")); return; }
            playNext();
        };
        items << it;
    }
    edgePanel->setItems(items);
    edgePanel->wireHandleMenu();
    edgePanel->onContextMenu = [this](const QPoint &g) {
        QMenu m(this);
        QAction *off = m.addAction(tr("ปิดปุ่มด่วนขอบขวา"));
        connect(off, &QAction::triggered, this, [this]() {
            settings->setValue("QuickEdge/On", false);
            edgePanel->setEnabledEdge(false);
            ui->detail->setDetail(tr("ปุ่มด่วนขอบขวา"), tr("ปิดแล้ว (เปิดได้ที่ เมนู › จอและเนื้อร้อง)"));
            ui->detail->show();
            detailTimer->start(3500);
        });
        m.exec(g);
    };
    edgePanel->setEnabledEdge(settings->value("QuickEdge/On", true).toBool());
}

void MainWindow::showEventSoundsQuickMenu(const QPoint &globalPos)
{
    ensureSoundPads();
    QMenu m(this);
    QAction *openWin = m.addAction(MenuIcons::make(MenuIcons::Drum),
                                   tr("เปิดหน้าต่าง เสียงพิธีการ / เอฟเฟกต์..."));
    connect(openWin, &QAction::triggered, this, [this]() {
        QTimer::singleShot(0, this, [this]() { openEventSounds(); });
    });
    if (soundPads && !soundPads->previewPlaying().isEmpty()) {
        QAction *st = m.addAction(tr("■  หยุดเสียงที่กำลังเล่น (%1)\tAlt+Backspace")
                                      .arg(SoundPads::fileLabel(soundPads->previewPlaying())));
        connect(st, &QAction::triggered, this, [this]() { stopAllSoundPads(); });
    }
    m.addSeparator();

    // Categories with sounds ready to play in 1 click directly from the popup menu
    const QVector<EventSoundsDialog::Cat> cats = EventSoundsDialog::allCategories(soundPads);
    for (const EventSoundsDialog::Cat &c : cats) {
        if (c.name.isEmpty() || c.files.isEmpty())
            continue;
        QMenu *sub = m.addMenu(QString("%1 (%2)").arg(c.name).arg(c.files.size()));
        QAction *openCat = sub->addAction(tr("เปิดหมวด \"%1\" ในหน้าต่างใหญ่...").arg(c.name));
        const QString catName = c.name;
        connect(openCat, &QAction::triggered, this, [this, catName]() {
            settings->setValue("EventSounds/Last", catName);
            QTimer::singleShot(0, this, [this]() { openEventSounds(); });
        });
        sub->addSeparator();
        for (const QString &file : c.files) {
            const QString label = SoundPads::fileLabel(file);
            QAction *a = sub->addAction(QString::fromUtf8("▶  ") + label);
            if (soundPads && soundPads->previewPlaying() == file)
                a->setText(QString::fromUtf8("■  ") + label + tr(" (กำลังเล่น - คลิกเพื่อหยุด)"));
            connect(a, &QAction::triggered, this, [this, file, label]() {
                if (!soundPads)
                    return;
                soundPads->preview(file);
                if (!soundPads->previewPlaying().isEmpty()) {
                    ui->detail->setDetail(tr("เอฟเฟกต์"), label);
                    ui->detail->show();
                    detailTimer->start(2500);
                }
                setFocus();
            });
        }
    }

    // Quick pads (Alt+1..9)
    if (soundPads) {
        m.addSeparator();
        QMenu *padsSub = m.addMenu(tr("แป้นเสียงเชียร์ด่วน (Alt+1..9): %1").arg(soundPads->bankName(soundPads->currentBank())));
        for (int i = 0; i < SoundPads::Count; ++i) {
            QAction *pa = padsSub->addAction(QString("Alt+%1  %2").arg(i + 1).arg(soundPads->label(i)));
            connect(pa, &QAction::triggered, this, [this, i]() { triggerSoundPad(i); setFocus(); });
        }
    }

    m.addSeparator();
    QAction *panelAct = m.addAction(tr("แสดงแป้นเสียงลอยบนจอ (กดได้ตลอดเวลา)"));
    panelAct->setCheckable(true);
    panelAct->setChecked(padsPanel && padsPanel->isVisible());
    connect(panelAct, &QAction::triggered, this, [this](bool on) { showSoundPadsPanel(on); setFocus(); });

    QAction *stopAllAct = m.addAction(tr("หยุดเสียงเอฟเฟกต์ทั้งหมด\tAlt+Backspace"));
    connect(stopAllAct, &QAction::triggered, this, [this]() { stopAllSoundPads(); setFocus(); });

    m.exec(globalPos - QPoint(0, m.sizeHint().height()));
    setFocus();
}

void MainWindow::openSoundFxManager()
{
    ensureSoundPads();
    QString show;
    const QString cur = soundPads->bankName(soundPads->currentBank());
    if (cur.startsWith(SoundPads::ownBankName(QString())))
        show = cur.mid(SoundPads::ownBankName(QString()).length());
    SoundFxManager dlg(dialogParent(), soundPads, show);
    dlg.onChanged = [this]() { if (padsPanel) padsPanel->refresh(); };
    dlg.exec();
    const int b = dlg.chosenBank().isEmpty() ? -1 : soundPads->findBank(SoundPads::ownBankName(dlg.chosenBank()));
    if (b > 0)
        soundPads->setBank(b);
    if (padsPanel)
        padsPanel->refresh();
    setFocus();
}

void MainWindow::openSoundPadsSettings()
{
    ensureSoundPads();
    SoundPadsDialog dlg(dialogParent(), soundPads);
    dlg.exec();
    if (padsPanel)
        padsPanel->refresh();
    setFocus();
}

void MainWindow::setSongLevelOn(bool on)
{
    songLevelOn = on;
    settings->setValue("SongLevelOn", on);
    applySongLevelGain(500);
}

void MainWindow::setSongLevelTarget(double lufs)
{
    songLevelTarget = lufs;
    settings->setValue("SongLevelOut", lufs);
    if (levelKnown || levelAdjusted) {          // the playing song follows the new target
        double l = -100.0;
        if (levelKnown && db) {
            double stored = std::nan("");
            db->songLevel(levelType, levelPath, &stored, nullptr);
            l = stored;
        } else {
            SongLevel::get().reading(&l, nullptr);
        }
        if (!std::isnan(l) && l > -70.0)
            levelAutoDb = autoLevelDbFor(levelMeasured = l);
    }
    applySongLevelGain(500);
}

// the song came to its end (by itself, or faded out after its last lyric / with End)
void MainWindow::songFinished()
{
    endingSong = false;
    playNext();
}

// End key / "จบเพลง": fade out, then as at the end of the song; pressed again it ends at once
void MainWindow::endSongSmoothly()
{
    if (!isSongPlaying()) {
        if (auto_playnext)
            playNext();
        else
            stop();
        return;
    }
    if (songInMedley() && player->isPlayerPlaying() && (player->midiSequencerTemp() != nullptr || playlist.size() > (playingIndex + 1))) {
        if (player->midiSequencerTemp() == nullptr && playlist.size() > (playingIndex + 1)) {
            loadNextMedley(playlist[playingIndex + 1]);
            if (medleyLoader) medleyLoader->wait();
        }
        if (player->midiSequencerTemp() != nullptr) {
            MidiSequencer *seq = player->midiSequencer();
            int nextBarTick = seq->midiFile()->tickFromBar(seq->currentBar() + 1);
            if (nextBarTick <= seq->positionTick() + seq->midiFile()->resorution() / 8)
                nextBarTick = seq->midiFile()->tickFromBar(seq->currentBar() + 2);
            seq->setEndTick(nextBarTick);
            ui->detail->setDetail(tr("เมดเลย์ "), tr("ส่งกลองเข้าเพลงถัดไปท้ายห้องดนตรี"));
            ui->detail->show();
            detailTimer->start(3000);
            return;
        }
    }
    // A MIDI song with no medley hand-off (medley off, or no next song in the queue): end like a
    // band ("ลูกจบ") - at the next bar line the band lands on beat 1, the drums play a fill bar,
    // then crash + kick. The song then ends as if by itself (next song, or stop when none).
    if (!endingSong && player->isPlayerPlaying() && player->midiSequencer() != nullptr) {
        MidiSequencer *seq = player->midiSequencer();
        if (!seq->isDrumHoldOn() && !seq->midiFile()->events().isEmpty()) {
            int nextBarTick = seq->midiFile()->tickFromBar(seq->currentBar() + 1);
            if (nextBarTick <= seq->positionTick() + seq->midiFile()->resorution() / 8)
                nextBarTick = seq->midiFile()->tickFromBar(seq->currentBar() + 2);
            if (nextBarTick < int(seq->midiFile()->events().last()->tick())) {
                seq->setEndingFill(true);
                seq->setEndTick(nextBarTick);
                endingSong = true;      // no lyric auto-cut on top; pressed again: ends at once
                ui->detail->setDetail(tr("จบเพลง"), tr("ส่งกลองจบเพลงท้ายห้องดนตรี"));
                ui->detail->show();
                detailTimer->start(3000);
                return;
            }
        }
    }
    auto finish = [this]() {
        endingSong = false;
        if (auto_playnext)
            songFinished();
        else
            stop();
    };
    if (endingSong) {                   // already fading out
        fadeTimer->stop();
        fadeDone = nullptr;
        finish();
        return;
    }
    endingSong = true;
    startFade(0.0, fadeOutMs, finish);
}

// pos: lyric position (MIDI ticks, or ms for MP3 + LRC); remainingMs: time to the end of the song
void MainWindow::checkEndAfterLyrics(qint64 pos, qint64 remainingMs)
{
    const bool medleyAutoCut = songInMedley() && player->medleyAutoCutOutro();
    if ((!endAfterLyrics && !medleyAutoCut) || endingSong)
        return;
    if (lastLyricPos == -2) {
        lastLyricPos = lyrWidget->lastActiveLyricTick();
        if (lastLyricPos <= 0) {
            const QVector<long> c = lyrWidget->curData();
            for (long v : c)
                if (v > lastLyricPos && v < 1000000) lastLyricPos = v;
        }
    }
    if (lastLyricPos < 0)
        return;

    long lyricCutTick = lastLyricPos;
    if (songInMedley() && player->midiSequencer() != nullptr) {
        lyricCutTick = player->midiSequencer()->findVocalReleaseTick(lastLyricPos);
    }

    if (pos < lyricCutTick) {           // still singing (or sustaining final vocal note)
        afterLyrics = false;
        return;
    }
    if (!afterLyrics) {
        afterLyrics = true;
        if (songInMedley()) {
            const int nextMedleyIdx = (remove_playlist ? 0 : playingIndex + 1);
            if (player->isPlayerPlaying() && (player->midiSequencerTemp() != nullptr || playlist.size() > nextMedleyIdx)) {
                if (player->midiSequencerTemp() == nullptr && playlist.size() > nextMedleyIdx) {
                    loadNextMedley(playlist[nextMedleyIdx]);
                    if (medleyLoader != nullptr && medleyLoader->isRunning())
                        medleyLoader->wait();
                }
                MidiSequencer *seq = player->midiSequencer();
                const int waitBars = player->medleyWaitBars();
                int currentBar = seq->barAtTick(uint32_t(seq->positionTick()));   // real musical bars
                const int targetBar = currentBar + 1 + waitBars;
                const int totalBars = seq->midiFile()->barCount();
                // Cut where the band's steady beat stops (ending hits / held final chord),
                // or `waitBars` after the last lyric, whichever comes first. The bridge then
                // carries the beat on with no "song stops, then drums start" gap.
                const int grooveEnd = seq->firstNonGrooveBar(currentBar + 1);
                int cutBar = qMin(targetBar, grooveEnd);
                QString reason = (cutBar == grooveEnd && grooveEnd < targetBar)
                                     ? QString("where the song's beat stops")
                                     : QString("%1 bar(s) after last lyric").arg(waitBars);

                // Finish the musical phrase: songs move in 4-bar phrases counted from the bar
                // where the singing starts. Cutting "N bars after the last word" in the middle
                // of a phrase sounded unfinished; the next phrase line is where the band lands.
                if (cutBar == targetBar) {
                    const int res = qMax(1, seq->midiFile()->resorution());
                    const long first = lyrWidget->firstSungLyricTick();
                    if (first > 0) {
                        int anchor = seq->barAtTick(uint32_t(first));
                        const double beatInBar = double(long(first) - long(seq->barStartTick(anchor))) / res;
                        if (beatInBar >= 2.5)       // a pick-up before the bar line: the phrase starts after it
                            ++anchor;
                        int phraseCut = cutBar;
                        while ((phraseCut - anchor) % 4 != 0)
                            ++phraseCut;
                        const int limit = (grooveEnd > currentBar) ? grooveEnd : phraseCut;
                        if (phraseCut > cutBar && phraseCut <= limit) {
                            reason = QString("end of the 4-bar phrase (phrases from bar %1; %2 bar(s) after last lyric at least)")
                                         .arg(anchor).arg(waitBars);
                            cutBar = phraseCut;
                        } else if (phraseCut > limit && limit > cutBar) {
                            reason = QString("where the song's beat stops (before the phrase end)");
                            cutBar = limit;
                        }
                    }
                }
                // A short ending (the band is about to land on its final chord): play the song's
                // own ending to the last note instead of cutting just before it.
                const int endBar = seq->barAtTick(uint32_t(seq->lastNoteOnTick())) + 1;
                const int kShortEndingBars = 8;
                if (endBar > cutBar && endBar - cutBar <= kShortEndingBars) {
                    reason = QString("short ending (%1 bar(s) left): played to the last note").arg(endBar - cutBar);
                    cutBar = endBar;
                } else if (totalBars > 0 && cutBar >= totalBars) {
                    cutBar = endBar;
                    reason = "after the last note";
                }
                int cutTick = int(seq->barStartTick(cutBar));
                if (cutTick <= seq->positionTick() + seq->midiFile()->resorution() / 2) {
                    ++cutBar;
                    cutTick = int(seq->barStartTick(cutBar));
                }
                if (seq->endTick() == 0 || seq->endTick() > cutTick)
                    seq->setEndTick(cutTick);
                MidiSequencer::timingLog(QString("outro cut: %1, at bar %2 (now bar %3, song has %4 bars)")
                                         .arg(reason).arg(cutBar).arg(currentBar).arg(totalBars));
            }
            return;
        }
        afterLyricsClock.start();
        return;
    }
    if (songInMedley())
        return;
    if (afterLyricsClock.elapsed() < qint64(endAfterLyricsSec) * 1000)
        return;
    if (remainingMs <= fadeOutMs + 1500)    // ends by itself in a moment anyway
        return;

    endingSong = true;
    const bool midi = !videoActive && !ytActive && mp3Stream == 0;
    startFade(0.0, fadeOutMs, [this, midi]() {
        if (midi) {                     // as at the natural end of a MIDI song
            scoreTimer->stop();
            showScore();
            stopRecording();
        }
        songFinished();
    });
}

void MainWindow::showTransitionDialog()
{
    QDialog dlg(dialogParent());
    dlg.setWindowTitle(tr("การต่อเพลง"));
    auto spin = [&dlg](double v, double max, double step, const QString &suffix) {
        QDoubleSpinBox *s = new QDoubleSpinBox(&dlg);
        s->setRange(0, max);
        s->setSingleStep(step);
        s->setDecimals(step < 1 ? 1 : 0);
        s->setValue(v);
        s->setSuffix(suffix);
        s->setMinimumWidth(110);
        return s;
    };
    const QString sec = tr(" วินาที");
    QDoubleSpinBox *fadeOut = spin(fadeOutMs / 1000.0, 10, 0.5, sec);
    QDoubleSpinBox *fadeIn = spin(fadeInMs / 1000.0, 3, 0.5, sec);
    QCheckBox *trim = new QCheckBox(tr("จบเพลงหลังเนื้อร้องท่อนสุดท้าย (ตัดดนตรีท้ายเพลงที่ยาว)"), &dlg);
    trim->setChecked(endAfterLyrics);
    QDoubleSpinBox *trimSec = spin(endAfterLyricsSec, 60, 1, sec);
    trimSec->setEnabled(endAfterLyrics);
    connect(trim, &QCheckBox::toggled, trimSec, &QWidget::setEnabled);

    auto note = [&dlg](const QString &t) {
        QLabel *l = new QLabel(t, &dlg);
        l->setWordWrap(true);
        l->setStyleSheet("color: gray;");
        return l;
    };
    QFormLayout *form = new QFormLayout();
    form->addRow(tr("ค่อยๆ เบาเสียงตอนจบเพลง:"), fadeOut);
    form->addRow(QString(), note(tr("ใช้ตอนกด End / จบเพลง และตอนตัดดนตรีท้ายเพลง  (0 = ตัดทันที)")));
    form->addRow(tr("ค่อยๆ ดังขึ้นตอนเริ่มเพลง:"), fadeIn);
    form->addRow(trim);
    form->addRow(tr("จบหลังเนื้อร้องสุดท้าย:"), trimSec);
    form->addRow(QString(), note(tr("เฉพาะเพลง NCN / MIDI / KAR และ MP3 ที่มีเนื้อร้อง  (เพลงวิดีโอและ YouTube จะเล่นจนจบ)")));

    QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    QVBoxLayout *v = new QVBoxLayout(&dlg);
    v->addLayout(form);
    v->addWidget(bb);
    if (dlg.exec() != QDialog::Accepted)
        return;

    settings->setValue("TransitionFadeOutMs", qRound(fadeOut->value() * 1000));
    settings->setValue("TransitionFadeInMs", qRound(fadeIn->value() * 1000));
    settings->setValue("TransitionEndAfterLyrics", trim->isChecked());
    settings->setValue("TransitionEndAfterLyricsSec", int(trimSec->value()));
    loadTransitionSettings();
    setFocus();
}

// ---- song requests from phones ----------------------------------------------------------------
