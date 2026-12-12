// MainWindow: Song requests from phones (request server), artist codes
#include "MainWindow_p.h"

void MainWindow::ensureRequestServer()
{
    if (reqServer)
        return;
    reqServer = new SongRequestServer(this);
    reqServer->setAutoApprove(settings->value("RequestAutoApprove", false).toBool());

    reqServer->searchLibrary = [this](const QString &text) {
        QJsonArray items;
        for (Song s : db->findSongs(text, 30))
            items.append(QJsonObject{ { "key", "L:" + s.songType() + "|" + s.path() },
                                      { "title", s.name() },
                                      { "artist", s.artist() + "  (" + s.id() + ")" } });
        return items;
    };
    reqServer->queueState = [this]() {
        QJsonObject st;
        if (isSongPlaying())
            st["now"] = QJsonObject{ { "title", playingSong.name() }, { "artist", playingSong.artist() } };
        QJsonArray q;
        for (int i = playingIndex + 1; i < playlist.count() && q.size() < 15; i++)
            q.append(QJsonObject{ { "title", playlist[i]->name() }, { "artist", playlist[i]->artist() } });
        st["queue"] = q;
        return st;
    };
    reqServer->addToQueue = [this](const SongRequestServer::Request &r) {
        if (r.key.startsWith("Y:")) {
            YtItem it;
            it.id = r.key.mid(2);
            it.title = r.title;
            it.channel = r.artist;
            it.seconds = r.seconds;
            addYouTubeToQueue(it, false);
            return true;
        }
        const QString rest = r.key.mid(2);
        const int bar = rest.indexOf('|');
        Song s;
        if (bar < 0 || !db->songByPath(rest.left(bar), rest.mid(bar + 1), &s))
            return false;
        addToPlaylist(&s);
        if (auto_playnext && !isSongPlaying())
            play(playlist.count() - 1);
        else {
            showPlaylist();
            timer2->start(playlist_timeout);
        }
        return true;
    };
    connect(reqServer, &SongRequestServer::requestsChanged, this, &MainWindow::updateRequestToast);

    // The owner's phone app: the program's main controls, the same functions as the keys and the
    // bar buttons. Commands: play pause stop prev next restart end | vol mute | key tempo vocal drum
    // songvol (value = +1 / -1) | pad (value = 0..8) bank padstop pads | qup qdown qdel qplay (value =
    // the place in the queue after the playing song, text = its title) | screen (the screen remote).
    reqServer->control = [this](const QString &cmd, int value, const QString &text) {
        auto paused = [this]() {
            if (mp3Stream)
                return !mp3Timer->isActive();
            if (videoActive)
                return videoPlayer->state() == QMediaPlayer::PausedState;
#ifdef PTHK_WEBENGINE
            if (ytActive)
                return ytPlayer->isPaused();
#endif
            return player->isPlayerPaused();
        };
        auto fail = [](const char *msg) { return QJsonObject{ { "ok", false }, { "msg", QString::fromUtf8(msg) } }; };
        const bool midiSong = !videoActive && !ytActive && !mp3Stream && !player->isPlayerStopped();
        const int dir = value > 0 ? 1 : -1;
        QJsonObject r{ { "ok", true } };
        // the same things the shop lock keeps from the keyboard
        static const QStringList locked{ "play", "pause", "stop", "prev", "next", "restart", "end", "vol", "mute",
                                         "qup", "qdown", "qdel", "qplay", "screen" };
        if (locked.contains(cmd) && isShopStrictLocked())
            return fail("โปรแกรมล็อกอยู่ ปลดล็อกที่เครื่องก่อน");
        if (cmd.startsWith('q')) {                  // a song in the queue, checked by its title
            const int i = playingIndex + 1 + value;
            if (value < 0 || i < 0 || i >= playlist.size() || playlist[i]->name() != text)
                return fail("คิวเพิ่งเปลี่ยน ลองอีกครั้ง");
            if (cmd == "qup" && i - 1 > playingIndex) {
                swapInPlaylist(i, i - 1);
            } else if (cmd == "qdown" && i + 1 < playlist.size()) {
                swapInPlaylist(i, i + 1);
            } else if (cmd == "qdel") {
                const QString gone = playlist[i]->name();
                removeFromPlaylist(i);
                if (i < playingIndex)
                    playingIndex--;
                ui->detail->setDetail(tr("เอาออกจากคิว "), gone);
                ui->detail->show();
                detailTimer->start(3000);
            } else if (cmd == "qplay") {
                play(i);
            }
        } else if (cmd == "play") {
            on_btnPlay_clicked();
        } else if (cmd == "pause") {
            if (!isSongPlaying())
                return fail("ยังไม่มีเพลงเล่นอยู่");
            if (paused())
                on_btnPlay_clicked();               // goes on from where it stopped
            else
                pause();
        } else if (cmd == "stop") {
            stop();
        } else if (cmd == "prev") {
            playPrevious();
        } else if (cmd == "next") {
            playNext();
        } else if (cmd == "restart") {
            if (playingSong.id() != "")
                play(-1);
        } else if (cmd == "end") {
            endSongSmoothly();
        } else if (cmd == "vol") {
            QSlider *s = ui->sliderVolume;
            const int step = (std::max)(1, (s->maximum() - s->minimum()) / 20);
            s->setValue(qBound(s->minimum(), s->value() + qBound(-5, value, 5) * step, s->maximum()));
        } else if (cmd == "mute") {
            on_btnVolumeMute_clicked();
        } else if (cmd == "key") {
            if (!isSongPlaying())
                return fail("ยังไม่มีเพลงเล่นอยู่");
            stepPlayingKey(dir);
        } else if (cmd == "tempo") {
            if (!midiSong)
                return fail("เปลี่ยนความเร็วได้เฉพาะเพลง MIDI");
            addBpmSpeed(dir);
        } else if (cmd == "vocal") {
            toggleVocalCut();
        } else if (cmd == "drum") {
            toggleDrumHold();
        } else if (cmd == "songvol") {
            if (!isSongPlaying())
                return fail("ยังไม่มีเพลงเล่นอยู่");
            changeSongLevel(dir);
        } else if (cmd == "pad") {
            if (value < 0 || value >= SoundPads::Count)
                return fail("ไม่มีแป้นนี้");
            triggerSoundPad(value);
        } else if (cmd == "bank") {
            nextSoundBank();
        } else if (cmd == "padstop") {
            stopAllSoundPads();
        } else if (cmd == "pads") {
            ensureSoundPads();                      // (first time: finds the sound banks on the disks)
        } else if (cmd == "screen") {
            if (!remoteServer)
                remoteServer = new RemoteServer(synthMix, this, this);
            if (!remoteServer->isRunning() && !remoteServer->start(RemoteServer::localAddresses().value(0)))
                return fail("เปิดจอรีโมตไม่ได้ (พอร์ต 8765-8774 ถูกใช้อยู่)");
            // every address of this computer (a phone on the home Wi-Fi, another on the PC's hotspot):
            // the app opens the first one it reaches
            QJsonArray urls;
            for (const QString &ip : RemoteServer::localAddresses()) {
                QUrl u(remoteServer->url());
                u.setHost(ip);
                urls.append(u.toString());
            }
            r["screen"] = urls;
        } else if (!cmd.isEmpty()) {
            return fail("โปรแกรมรุ่นนี้ยังไม่มีคำสั่งนี้");
        }
        const QSlider *s = ui->sliderVolume;
        r["playing"] = isSongPlaying();
        r["paused"] = isSongPlaying() && paused();
        r["vol"] = s->value() - s->minimum();
        r["volMax"] = s->maximum() - s->minimum();
        r["muted"] = !s->isEnabled();
        r["key"] = playingSong.transpose();
        r["midi"] = midiSong;
        r["bpm"] = midiSong ? player->currentBpm() : 0;
        r["tempo"] = midiSong ? player->bpmSpeed() : 0;
        r["vocalOff"] = ui->chMix->isMuteVoice();
        r["drumHold"] = midiSong && player->isDrumHoldOn();
        r["songDb"] = levelOffsetDb;
        if (soundPads) {
            QJsonArray pads;
            for (int i = 0; i < SoundPads::Count; i++)
                pads.append(soundPads->label(i));
            r["pads"] = pads;
            r["bank"] = soundPads->bankName(soundPads->currentBank());
        }
        return r;
    };

    reqServer->cheerEmojiOn = settings->value("Cheer/Emoji", true).toBool();
    reqServer->cheerSoundOn = settings->value("Cheer/Sound", true).toBool();
    reqServer->cheerSwitched = [this]() {
        settings->setValue("Cheer/Emoji", reqServer->cheerEmojiOn);
        settings->setValue("Cheer/Sound", reqServer->cheerSoundOn);
    };
    connect(reqServer, &SongRequestServer::cheer, this, &MainWindow::showCheer);

    reqToast = new QFrame(this);
    reqToast->setStyleSheet("QFrame { background: rgba(20, 22, 28, 230); border: 1px solid #3a7bd5; border-radius: 10px; }"
                            "QLabel { color: white; background: transparent; border: none; }"
                            "QPushButton { color: white; border: none; border-radius: 6px; padding: 4px 10px; }");
    new QVBoxLayout(reqToast);
    reqToast->hide();
}

// what waits for approval, top right of the player; buttons never take the keyboard focus
void MainWindow::updateRequestToast()
{
    if (!reqToast)
        return;
    QLayout *lay = reqToast->layout();
    while (QLayoutItem *li = lay->takeAt(0)) {
        if (li->widget())
            li->widget()->deleteLater();
        if (li->layout()) {
            while (QLayoutItem *c = li->layout()->takeAt(0)) {
                if (c->widget()) c->widget()->deleteLater();
                delete c;
            }
        }
        delete li;
    }
    const QList<SongRequestServer::Request> wait = reqServer->pending();
    if (wait.isEmpty()) {
        reqToast->hide();
        return;
    }
    QLabel *head = new QLabel(tr("คำขอเพลงจากมือถือ (%1)").arg(wait.size()), reqToast);
    QFont hf = head->font();
    hf.setBold(true);
    head->setFont(hf);
    lay->addWidget(head);
    for (int i = 0; i < wait.size() && i < 5; i++) {
        const SongRequestServer::Request r = wait[i];
        QHBoxLayout *row = new QHBoxLayout();
        QLabel *t = new QLabel(r.title.left(48) + "\n" + (r.who.isEmpty() ? tr("ไม่ระบุชื่อ") : r.who), reqToast);
        QPushButton *ok = new QPushButton(tr("อนุมัติ"), reqToast);
        QPushButton *no = new QPushButton(tr("ไม่"), reqToast);
        ok->setStyleSheet("QPushButton { background: #2e9e5b; color: white; font-weight: bold; border-radius: 5px; padding: 5px 14px; min-width: 68px; }");
        no->setStyleSheet("QPushButton { background: #c94a4a; color: white; font-weight: bold; border-radius: 5px; padding: 5px 14px; min-width: 54px; }");
        for (QPushButton *b : { ok, no })
            b->setFocusPolicy(Qt::NoFocus);
        const int id = r.id;
        connect(ok, &QPushButton::clicked, this, [this, id]() { reqServer->decide(id, true); });
        connect(no, &QPushButton::clicked, this, [this, id]() { reqServer->decide(id, false); });
        row->addWidget(t, 1);
        row->addWidget(ok);
        row->addWidget(no);
        static_cast<QVBoxLayout *>(lay)->addLayout(row);
    }
    reqToast->setFixedWidth(360);
    reqToast->adjustSize();
    reqToast->move(width() - reqToast->width() - 16, 16);
    reqToast->raise();
    reqToast->show();
}

// a cheer from a phone: the emoji floats up the player's screen and the 2nd screen; a cheer sound
// plays one of PTHK's own sounds (one at a time) with its emoji
void MainWindow::showCheer(int emoji, int sound, const QString &who)
{
    QString e = SongRequestServer::cheerEmojis().value(emoji);
    if (sound >= 0 && sound < SongRequestServer::cheerSounds().size()) {
        const SongRequestServer::CheerSound c = SongRequestServer::cheerSounds().at(sound);
        e = c.emoji;
        QString file;
        for (const QString &f : SoundPads::soundFiles(SoundPads::builtinRoot() + QString::fromUtf8("/พื้นฐาน")))
            if (SoundPads::fileLabel(f).contains(c.fileWords)) {
                file = f;
                break;
            }
        ensureSoundPads();
        if (soundPads)
            soundPads->playCheer(file);
    }
    if (e.isEmpty())
        return;
    auto show = [&](QPointer<CheerOverlay> &o, QWidget *host) {
        if (!host)
            return;
        if (!o) {
            o = new CheerOverlay(host);
            if (host == ui->centralWidget)
                o->reserveBottom = [this]() { return ui->frameControl->isVisible() ? ui->frameControl->height() : 0; };
        }
        o->add(e, who);
    };
    show(cheerMain, ui->centralWidget);
    show(cheerSecond, secondMonitor && secondLyr ? static_cast<QWidget *>(secondMonitor) : nullptr);
}

// over the internet (Remote/MqttLink.h): the room and admin keys are made once and kept, so QR codes
// printed for the tables keep working; "สร้างห้องใหม่" makes new ones
void MainWindow::startOnlineRequests()
{
    ensureRequestServer();
    if (settings->value("Remote/RoomKey").toString().isEmpty()) {
        settings->setValue("Remote/RoomKey", RoomCrypto::newKey());
        settings->setValue("Remote/AdminKey", RoomCrypto::newKey());
    }
    reqServer->startOnline(settings->value("Remote/RoomKey").toString(), settings->value("Remote/AdminKey").toString(),
                           settings->value("Remote/Broker", SongRequestServer::defaultBroker()).toString());
}

QString MainWindow::onlineRequestUrl(bool owner) const
{
    return reqServer ? reqServer->onlineUrl(settings->value("Remote/PageUrl", SongRequestServer::defaultPage()).toString(),
                                            settings->value("Remote/BrokerWs", SongRequestServer::defaultWsBroker()).toString(), owner)
                     : QString();
}

void MainWindow::showSongRequestDialog()
{
    ensureRequestServer();
    QDialog dlg(dialogParent());
    dlg.setWindowTitle(tr("ขอเพลงจากมือถือ"));

    QComboBox *mode = new QComboBox(&dlg);
    mode->addItem(tr("ผ่านอินเทอร์เน็ต: มือถือใช้เน็ตอะไรก็ได้ (4G/5G หรือ Wi-Fi ไหนก็ได้)"), "online");
    mode->addItem(tr("Wi-Fi ในร้าน: มือถือต้องต่อ Wi-Fi วงเดียวกับคอมพิวเตอร์ (ใช้ได้แม้เน็ตร้านล่ม)"), "wifi");
    mode->setCurrentIndex(settings->value("Remote/Mode", "online").toString() == "wifi" ? 1 : 0);
    QComboBox *ip = new QComboBox(&dlg);
    ip->addItems(RemoteServer::localAddresses());
    QLabel *ipLabel = new QLabel(tr("เครือข่าย (IP):"), &dlg);
    QLabel *status = new QLabel(&dlg);
    QPushButton *onOff = new QPushButton(&dlg);
    QPushButton *newRoom = new QPushButton(tr("สร้างห้องใหม่"), &dlg);
    newRoom->setToolTip(tr("สร้างรหัสห้องและรหัสเจ้าของใหม่ QR เดิม (รวมที่พิมพ์ติดโต๊ะไว้) จะใช้ไม่ได้อีก"));
    QrWidget *qrC = new QrWidget(&dlg), *qrO = new QrWidget(&dlg);
    QLabel *urlC = new QLabel(&dlg), *urlO = new QLabel(&dlg);
    for (QLabel *l : { urlC, urlO }) {
        l->setTextInteractionFlags(Qt::TextSelectableByMouse);
        l->setAlignment(Qt::AlignCenter);
        l->setWordWrap(true);
        l->setMaximumWidth(300);
        QFont f = l->font();
        f.setPointSizeF(f.pointSizeF() * 0.85);
        l->setFont(f);
    }
    QCheckBox *autoOk = new QCheckBox(tr("อนุมัติอัตโนมัติ (คำขอเข้าคิวทันที ไม่ต้องรอเจ้าของ)"), &dlg);
    autoOk->setChecked(reqServer->autoApprove());
    QCheckBox *cheerE = new QCheckBox(tr("ให้ลูกค้ากดอิโมจิลอยขึ้นจอได้ (👏 ❤️ 🔥 😂 ...)"), &dlg);
    QCheckBox *cheerS = new QCheckBox(tr("ให้ลูกค้ากดเสียงเชียร์ได้ (ปรบมือ กลองรัว แตรเชียร์ ตบมุก)"), &dlg);
    cheerE->setChecked(reqServer->cheerEmojiOn);
    cheerS->setChecked(reqServer->cheerSoundOn);
    connect(cheerE, &QCheckBox::toggled, &dlg, [this](bool on) {
        reqServer->cheerEmojiOn = on;
        reqServer->cheerSwitched();
    });
    connect(cheerS, &QCheckBox::toggled, &dlg, [this](bool on) {
        reqServer->cheerSoundOn = on;
        reqServer->cheerSwitched();
    });
    QLabel *hint = new QLabel(&dlg);
    hint->setWordWrap(true);
    hint->setStyleSheet("color: gray;");

    QDialog *pd = &dlg;
    auto online = [mode]() { return mode->currentData().toString() == "online"; };
    auto refresh = [=]() {
        const bool on = online() ? reqServer->isOnline() : reqServer->isRunning();
        const QString c = !on ? QString() : online() ? onlineRequestUrl(false) : reqServer->customerUrl();
        const QString o = !on ? QString() : online() ? onlineRequestUrl(true) : reqServer->ownerUrl();
        qrC->setText(c);
        qrO->setText(o);
        urlC->setText(c);
        urlO->setText(online() ? (o.isEmpty() ? QString() : tr("(ลิงก์เจ้าของมีรหัสลับ ห้ามแชร์)")) : o);
        onOff->setText(on ? tr("ปิดการขอเพลง") : tr("เปิดการขอเพลงจากมือถือ"));
        ip->setVisible(!online());
        ipLabel->setVisible(!online());
        newRoom->setVisible(online());
        status->setVisible(online() && on);
        if (online() && on)
            status->setText(reqServer->onlineUp() ? tr("<span style='color:#2e9e5b'>●</span> ต่อกับตัวกลางแล้ว มือถือขอเพลงได้")
                                                  : tr("<span style='color:#d08a00'>●</span> กำลังต่อกับตัวกลาง... (ต้องมีอินเทอร์เน็ต)"));
        hint->setText(online()
            ? tr("ลูกค้า: สแกน QR ซ้าย  •  เจ้าของ: สแกน QR ขวา อนุมัติและตั้งค่าได้จากมือถือ (อย่าให้คนอื่นเห็น QR ขวา)\n"
                 "QR เดิมใช้ได้ตลอด พิมพ์ติดโต๊ะได้ ข้อความทุกอย่างเข้ารหัสด้วยรหัสห้อง  •  เปิดไว้แล้วโปรแกรมจะเปิดให้เองทุกครั้งที่เริ่ม")
            : tr("ลูกค้า: สแกน QR ซ้าย ค้นหาเพลงแล้วกด \"ขอเพลง\"  •  เจ้าของ: สแกน QR ขวา อนุมัติได้จากมือถือ\n"
                 "คำขอจะขึ้นมุมขวาบนของโปรแกรมด้วย  •  มือถือต้องใช้ Wi-Fi เดียวกับคอมพิวเตอร์"));
        pd->adjustSize();
    };
    connect(reqServer, &SongRequestServer::onlineChanged, &dlg, refresh);
    connect(mode, QOverload<int>::of(&QComboBox::activated), &dlg, [=](int) {
        settings->setValue("Remote/Mode", mode->currentData().toString());
        refresh();
    });
    connect(onOff, &QPushButton::clicked, &dlg, [=]() {
        if (online()) {
            if (reqServer->isOnline()) {
                reqServer->stopOnline();
                settings->setValue("Remote/OnlineOn", false);
            } else {
                startOnlineRequests();
                settings->setValue("Remote/OnlineOn", true);
            }
        } else if (reqServer->isRunning())
            reqServer->stop();
        else if (ip->currentText().isEmpty() || !reqServer->start(ip->currentText()))
            QMessageBox::warning(dialogParent(), tr("ขอเพลงจากมือถือ"), tr("เปิดไม่สำเร็จ (ไม่พบเครือข่าย Wi-Fi/LAN หรือพอร์ตไม่ว่าง)"));
        refresh();
    });
    connect(newRoom, &QPushButton::clicked, &dlg, [=]() {
        if (QMessageBox::question(dialogParent(), tr("สร้างห้องใหม่"),
                                  tr("QR ลูกค้าและ QR เจ้าของเดิมทั้งหมดจะใช้ไม่ได้อีก (รวมที่พิมพ์ติดโต๊ะไว้)\nต้องการสร้างห้องใหม่หรือไม่?"))
            != QMessageBox::Yes)
            return;
        settings->setValue("Remote/RoomKey", RoomCrypto::newKey());
        settings->setValue("Remote/AdminKey", RoomCrypto::newKey());
        if (reqServer->isOnline())
            startOnlineRequests();
        refresh();
    });
    connect(ip, QOverload<int>::of(&QComboBox::activated), &dlg, [=](int) {
        if (reqServer->isRunning()) {
            reqServer->start(ip->currentText());
            refresh();
        }
    });
    connect(autoOk, &QCheckBox::toggled, &dlg, [this](bool on) {
        settings->setValue("RequestAutoApprove", on);
        reqServer->setAutoApprove(on);
    });

    QGridLayout *g = new QGridLayout();
    QLabel *lc = new QLabel(tr("QR ลูกค้า (ขอเพลง)"), &dlg), *lo = new QLabel(tr("QR เจ้าของ (อนุมัติ)"), &dlg);
    for (QLabel *l : { lc, lo }) {
        QFont f = l->font();
        f.setBold(true);
        l->setFont(f);
        l->setAlignment(Qt::AlignCenter);
    }
    g->addWidget(lc, 0, 0);
    g->addWidget(lo, 0, 1);
    g->addWidget(qrC, 1, 0, Qt::AlignCenter);
    g->addWidget(qrO, 1, 1, Qt::AlignCenter);
    g->addWidget(urlC, 2, 0);
    g->addWidget(urlO, 2, 1);

    QHBoxLayout *top = new QHBoxLayout();
    top->addWidget(new QLabel(tr("เชื่อมต่อแบบ:"), &dlg));
    top->addWidget(mode, 1);
    QHBoxLayout *net = new QHBoxLayout();
    net->addWidget(ipLabel);
    net->addWidget(ip, 1);
    QHBoxLayout *btns = new QHBoxLayout();
    btns->addWidget(onOff, 1);
    btns->addWidget(newRoom);
    QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    QVBoxLayout *v = new QVBoxLayout(&dlg);
    v->addLayout(top);
    v->addLayout(net);
    v->addLayout(btns);
    v->addWidget(status);
    v->addLayout(g);
    v->addWidget(autoOk);
    v->addWidget(cheerE);
    v->addWidget(cheerS);
    v->addWidget(hint);
    v->addWidget(bb);
    refresh();
    dlg.exec();
    setFocus();
}

// ---- codes by artist ------------------------------------------------------------------------------

// after songs were added: they get codes in their artist's run (only once codes are in use)
void MainWindow::refreshArtistCodes()
{
    const SongDatabase::CodeStats st = db->artistCodeStats();
    if (st.songs == 0)
        return;
    db->assignArtistCodes(st.first, settings->value("ArtistCodeReserve", 10).toInt(), false);
}

void MainWindow::showArtistCodeDialog()
{
    QDialog dlg(dialogParent());
    dlg.setWindowTitle(tr("จัดรหัสเพลงตามศิลปิน"));
    dlg.setMinimumWidth(520);

    QLabel *intro = new QLabel(tr("ให้รหัส 7 หลักกับทุกเพลง เรียงตามศิลปิน (เพลงของศิลปินเดียวกันได้เลขติดกัน เรียงตามชื่อเพลง) "
                                  "และเว้นเลขท้ายของแต่ละศิลปินไว้ให้เพลงใหม่ของศิลปินคนนั้น\n"
                                  "รหัสเดิมของเพลงยังใช้ได้ตามปกติ ไฟล์เพลงไม่ถูกแก้ไข (ใช้ร่วมกับโปรแกรมอื่นได้)\n"
                                  "จัดซ้ำได้ทุกเมื่อ รหัสที่ให้ไปแล้วจะไม่เปลี่ยน เพลงที่เพิ่มใหม่จะได้รหัสในช่วงของศิลปินของตัวเอง"), &dlg);
    intro->setWordWrap(true);

    QSpinBox *start = new QSpinBox(&dlg);
    start->setRange(1000000, 9000000);
    start->setSingleStep(100000);
    QSpinBox *reserve = new QSpinBox(&dlg);
    reserve->setRange(0, 200);
    reserve->setValue(settings->value("ArtistCodeReserve", 10).toInt());
    reserve->setSuffix(tr(" เลข"));
    QLabel *status = new QLabel(&dlg);
    status->setWordWrap(true);

    auto refresh = [=]() {
        const SongDatabase::CodeStats st = db->artistCodeStats();
        start->setValue(st.songs > 0 ? int(st.first) : 8000000);
        start->setEnabled(st.songs == 0);
        status->setText(st.songs == 0 ? tr("ยังไม่ได้จัดรหัส")
                                      : tr("จัดรหัสแล้ว %1 เพลง %2 ศิลปิน  (รหัส %3 - %4)\nพิมพ์รหัส 7 หลักแล้วกด Enter เพื่อเล่นได้เลย")
                                            .arg(st.songs).arg(st.artists).arg(st.first).arg(st.last));
    };

    auto run = [=](bool fresh) {
        settings->setValue("ArtistCodeReserve", reserve->value());
        QApplication::setOverrideCursor(Qt::WaitCursor);
        const SongDatabase::CodeStats st = db->assignArtistCodes(start->value(), reserve->value(), fresh);
        QApplication::restoreOverrideCursor();
        refresh();
        QMessageBox::information(dialogParent(), tr("จัดรหัสเพลงตามศิลปิน"),
                                 tr("ให้รหัสใหม่ %1 เพลง\nเพลงที่ไม่มีไฟล์แล้ว (คืนรหัส) %2 เพลง\nทั้งหมด %3 เพลง %4 ศิลปิน")
                                     .arg(st.added).arg(st.removed).arg(st.songs).arg(st.artists));
    };

    QPushButton *bAssign = new QPushButton(tr("จัดรหัส / ให้รหัสเพลงใหม่"), &dlg);
    QPushButton *bFresh = new QPushButton(tr("ล้างแล้วจัดใหม่ทั้งหมด..."), &dlg);
    QPushButton *bExport = new QPushButton(tr("ส่งออกสมุดเพลง (Excel / CSV)..."), &dlg);
    connect(bAssign, &QPushButton::clicked, &dlg, [=]() { run(false); });
    connect(bFresh, &QPushButton::clicked, &dlg, [=]() {
        if (QMessageBox::question(dialogParent(), tr("จัดรหัสเพลงตามศิลปิน"),
                                  tr("รหัสตามศิลปินทั้งหมดจะเปลี่ยนใหม่ สมุดเพลงที่พิมพ์ไว้จะใช้ไม่ได้\nต้องการจัดใหม่ทั้งหมดหรือไม่?"))
                == QMessageBox::Yes)
            run(true);
    });
    connect(bExport, &QPushButton::clicked, &dlg, [=]() {
        const QString file = QFileDialog::getSaveFileName(dialogParent(), tr("ส่งออกสมุดเพลง"),
                QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + tr("/สมุดเพลง PTHK Karaoke.csv"),
                tr("ไฟล์ CSV (เปิดด้วย Excel) (*.csv)"));
        if (file.isEmpty())
            return;
        if (db->exportSongBook(file))
            QMessageBox::information(dialogParent(), tr("ส่งออกสมุดเพลง"), tr("บันทึกแล้ว:\n") + file);
        else
            QMessageBox::warning(dialogParent(), tr("ส่งออกสมุดเพลง"), tr("บันทึกไม่สำเร็จ"));
    });

    QFormLayout *form = new QFormLayout();
    form->addRow(tr("รหัสเริ่มต้น:"), start);
    form->addRow(tr("เว้นเลขให้เพลงใหม่ ต่อศิลปิน:"), reserve);
    QHBoxLayout *buttons = new QHBoxLayout();
    buttons->addWidget(bAssign);
    buttons->addWidget(bFresh);
    QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    QVBoxLayout *v = new QVBoxLayout(&dlg);
    v->addWidget(intro);
    v->addLayout(form);
    v->addWidget(status);
    v->addLayout(buttons);
    v->addWidget(bExport);
    v->addWidget(bb);
    refresh();
    dlg.exec();
    setFocus();
}
