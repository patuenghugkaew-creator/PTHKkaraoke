#include "SettingsDialog.h"
#include "ui_SettingsDialog.h"

#include <QDir>
#include <QFileDialog>
#include <QMessageBox>
#include <QFontDialog>
#include <QColorDialog>
#include <QFile>
#include <QFileInfo>
#include <QApplication>
#include <QSettings>
#include <QClipboard>
#include <QDialog>
#include <QBoxLayout>
#include <QRadioButton>
#include <QElapsedTimer>
#include <cmath>
#include <bass.h>
#include <bassmidi.h>

#include "Config.h"
#include "PerfMode.h"
#include "Utils.h"
#include "Midi/MidiHelper.h"
#include "Midi/AsioOutput.h"
#include <QGroupBox>
#include <QComboBox>
#include <QCheckBox>
#include <QLabel>
#include <QVBoxLayout>
#include <QGridLayout>
#include <QSignalBlocker>
#include <QLineEdit>
#include <QPushButton>
#include <QLocale>
#include <QTimer>
#include <QSlider>
#include <QScrollArea>
#include <QScrollBar>
#include <functional>
#include <memory>
#include <QFrame>
#include <QPushButton>
#include <QHBoxLayout>
#include <QDoubleSpinBox>
#include <QLineEdit>
#include <QListWidget>
#include <QDesktopServices>
#include <QUrl>
#include <QPainter>
#include <QPalette>
#include "version.h"
#include "Widgets/MenuIcons.h"
#include "Dialogs/MapSoundfontDialog.h"
#include "Dialogs/MultiSoundfontDialog.h"
#include "Dialogs/MapChannelDialog.h"
#include "Dialogs/Equalizer31BandDialog.h"
#include "Dialogs/Chorus2Dialog.h"
#include "Dialogs/Reverb2Dialog.h"

SettingsDialog::SettingsDialog(QWidget *parent, MainWindow *m) :
    QDialog(parent),
    ui(new Ui::SettingsDialog)
{
    ui->setupUi(this);
    this->mainWin = m;
    settings = new QSettings(Config::CONFIG_APP_FILE_PATH, QSettings::IniFormat);
    db = mainWin->database();


    { // ทั่วไป
        ui->chbRemoveFromList->setChecked( mainWin->removeFromPlaylist() );
        ui->chbAutoPlaynext->setChecked( mainWin->autoPlayNext() );

        ui->spinSearch->setValue( mainWin->searchTimeout() );
        ui->spinPlaylist->setValue( mainWin->playlistTimout() );

//        int bg = settings->value("BackgroundType", 0).toInt();
//        QString color = settings->value("BackgroundColor", "#525252").toString();
//        QString img = settings->value("BackgroundImage", "").toString();

        ui->lbBgColor->setText(mainWin->backgroundWidget()->backgroundColor().name());
        ui->lbBgColor->setStyleSheet("background-color : " + ui->lbBgColor->text());
        ui->leBgImgPath->setText(mainWin->backgroundWidget()->backgroundImage());
        switch (mainWin->backgroundWidget()->backgroundType()) {
        case Background::Color:
            ui->radioBgColor->setChecked(true);
            ui->lbBgImgN->setEnabled(false);
            ui->btnBgImg->setEnabled(false);
            ui->leBgImgPath->setEnabled(false);
            break;
        case Background::Image:
            ui->radioBgImg->setChecked(true);
            ui->lbBgColorN->setEnabled(false);
            ui->lbBgColor->setEnabled(false);
            ui->btnBgColor->setEnabled(false);
            break;
        default:
            break;
        }

        { // background: slideshow and video, next to colour / picture
            QWidget *box = ui->radioBgColor->parentWidget();
            QBoxLayout *lay = qobject_cast<QBoxLayout *>(box->layout());
            Background *bg = mainWin->backgroundWidget();
            if (lay) {
                // slideshow
                QRadioButton *rSlide = new QRadioButton(tr("สไลด์ภาพ (หลายภาพ เปลี่ยนเองตามเวลา)"), box);
                QLabel *slideInfo = new QLabel(box);
                QPushButton *btnSlide = new QPushButton(tr("เลือกภาพ / ตั้งค่า..."), box);
                QHBoxLayout *slideRow = new QHBoxLayout();
                slideRow->addWidget(slideInfo, 1);
                slideRow->addWidget(btnSlide);
                // video
                QRadioButton *rVideo = new QRadioButton(tr("วิดีโอ (เล่นวนทุกไฟล์ในโฟลเดอร์ ไม่มีเสียง)"), box);
                QLineEdit *videoDir = new QLineEdit(QDir::toNativeSeparators(
                        settings->value("BackgroundVideoDir", bg->backgroundVideoDir()).toString()), box);
                videoDir->setReadOnly(true);
                QPushButton *btnVideo = new QPushButton("...", box);
                btnVideo->setFixedWidth(ui->btnBgImg->sizeHint().width());
                QHBoxLayout *videoRow = new QHBoxLayout();
                videoRow->addWidget(videoDir, 1);
                videoRow->addWidget(btnVideo);

                lay->addSpacing(8);
                lay->addWidget(rSlide);
                lay->addLayout(slideRow);
                lay->addSpacing(8);
                lay->addWidget(rVideo);
                lay->addLayout(videoRow);

                auto refreshSlide = [this, slideInfo]() {
                    const int n = settings->value("Slideshow/Files").toStringList().count();
                    slideInfo->setText(n > 0 ? tr("มีภาพ %1 ภาพ เปลี่ยนทุก %2 วินาที")
                                                   .arg(n).arg(settings->value("Slideshow/IntervalSec", 15).toInt())
                                             : tr("ยังไม่ได้เลือกภาพ"));
                };
                refreshSlide();
                if (bg->backgroundType() == Background::Slideshow)
                    rSlide->setChecked(true);
                else if (bg->backgroundType() == Background::Video)
                    rVideo->setChecked(true);

                auto syncChecks = [this, rSlide, rVideo]() {
                    switch (mainWin->backgroundWidget()->backgroundType()) {
                    case Background::Color: ui->radioBgColor->setChecked(true); break;
                    case Background::Image: ui->radioBgImg->setChecked(true); break;
                    case Background::Slideshow: rSlide->setChecked(true); break;
                    case Background::Video: rVideo->setChecked(true); break;
                    }
                };
                auto openSlides = [this, refreshSlide, syncChecks]() {
                    mainWin->showSlideshowDialog();
                    refreshSlide();
                    syncChecks();
                };
                connect(btnSlide, &QPushButton::clicked, this, openSlides);
                connect(rSlide, &QRadioButton::clicked, this, [this, openSlides]() {
                    if (settings->value("Slideshow/Files").toStringList().isEmpty()) {
                        openSlides();           // no pictures yet: choose them first
                        return;
                    }
                    settings->setValue("BackgroundType", int(Background::Slideshow));
                    mainWin->applySlideshowFromSettings(mainWin->backgroundWidget());
                    mainWin->backgroundWidget()->setBackgroundType(Background::Slideshow);
                    if (mainWin->secondMonitorDlg() != nullptr) {
                        mainWin->applySlideshowFromSettings(mainWin->secondMonitorDlg()->backgroundWidget());
                        mainWin->secondMonitorDlg()->backgroundWidget()->setBackgroundType(Background::Slideshow);
                    }
                });
                auto chooseVideo = [this, videoDir, syncChecks]() {
                    const QString p = QFileDialog::getExistingDirectory(this, tr("เลือกโฟลเดอร์วิดีโอพื้นหลัง"),
                            QDir::fromNativeSeparators(videoDir->text()), QFileDialog::ShowDirsOnly);
                    if (!p.isEmpty()) {
                        if (mainWin->backgroundWidget()->setBackgroundVideoDir(p) == 0)
                            QMessageBox::information(this, tr("พื้นหลังวิดีโอ"), tr("ไม่พบไฟล์วิดีโอในโฟลเดอร์นี้"));
                        else {
                            videoDir->setText(QDir::toNativeSeparators(p));
                            mainWin->setBackgroundVideoFolder(p);
                        }
                    }
                    syncChecks();
                };
                connect(btnVideo, &QPushButton::clicked, this, chooseVideo);
                connect(rVideo, &QRadioButton::clicked, this, [this, videoDir, chooseVideo]() {
                    const QString d = QDir::fromNativeSeparators(videoDir->text());
                    if (d.isEmpty() || !QDir(d).exists()) {
                        chooseVideo();
                        return;
                    }
                    mainWin->setBackgroundVideoFolder(d);
                });
            }
        }

        { // automatic update
            ui->spinUpdateInterval->setMaximum(24 * 7);
            ui->spinUpdateInterval->setValue(qBound(1, settings->value("Update/IntervalHours", 24).toInt(), 24 * 7));
            const bool on = settings->value("Update/Auto", true).toBool();
            ui->chbAutoCheckUpdate->setChecked(on);
            ui->lbUpdateInterval->setEnabled(on);
            ui->spinUpdateInterval->setEnabled(on);
            connect(ui->spinUpdateInterval, SIGNAL(valueChanged(int)), this, SLOT(onSpinUpdateValueChanged(int)));
        }

        connect(ui->spinSearch, SIGNAL(valueChanged(int)), this, SLOT(onSpinSearchValueChanged(int)));
        connect(ui->spinPlaylist, SIGNAL(valueChanged(int)), this, SLOT(onSpinPlaylistValueChanged(int)));

        connect(ui->radioBgColor, SIGNAL(toggled(bool)), this, SLOT(onRadioBgColorToggled(bool)));
        connect(ui->radioBgImg, SIGNAL(toggled(bool)), this, SLOT(onRadioBgImgToggled(bool)));


        // playlist
        //connect(ui->chbRemoveFromList, SIGNAL(toggled(bool)), this, SLOT(on_chbRemoveFromList_toggled(bool)));

        // background
        //connect(ui->radioBgColor, SIGNAL(toggled(bool)), this, SLOT(on_radioBgColor_toggled(bool)));
        //connect(ui->radioBgImg, SIGNAL(toggled(bool)), this, SLOT(on_radioBgImg_toggled(bool)));
    }


    // Lyrics
    {
        QFont font = mainWin->lyricsWidget()->textFont();
        setLabelFontInfo(&font);

        int l1y = mainWin->lyricsWidget()->line1Y();
        int l2y = mainWin->lyricsWidget()->line2Y();
        int anmtTime = mainWin->lyricsWidget()->animationTime();
        bool autosize = mainWin->lyricsWidget()->isAutoFontSize();
        ui->spinLint1Y->setValue(l1y);
        ui->spinLint2Y->setValue(l2y);
        ui->spinAnmtTime->setValue(anmtTime);
        ui->chbLyrAutoSize->setChecked(autosize);

        LinePosition l1 = mainWin->lyricsWidget()->line1Position();
        LinePosition l2 = mainWin->lyricsWidget()->line2Position();
        ui->cbLine1X->setCurrentIndex(static_cast<int>(l1));
        ui->cbLine2X->setCurrentIndex(static_cast<int>(l2));

        QString textColor =  mainWin->lyricsWidget()->textColor().name();
        QString textBorderColor = mainWin->lyricsWidget()->textBorderColor().name();
        QString textBorderOutColor = mainWin->lyricsWidget()->textBorderOutColor().name();
        int tW = mainWin->lyricsWidget()->textBorderWidth();
        int tOW = mainWin->lyricsWidget()->textBorderOutWidth();
        ui->lbTextColor->setText(textColor);
        ui->lbTextColor->setStyleSheet("background-color : " + textColor);
        ui->lbTextBorderColor->setText(textBorderColor);
        ui->lbTextBorderColor->setStyleSheet("background-color : " + textBorderColor);
        ui->lbTextBorderOutColor->setText(textBorderOutColor);
        ui->lbTextBorderOutColor->setStyleSheet("background-color : " + textBorderOutColor);
        ui->spinTextBorderWidth->setValue(tW);
        ui->spinTextBorderOutWidth->setValue(tOW);


        QString curColor =  mainWin->lyricsWidget()->curColor().name();
        ui->lbCurColor->setStyleSheet("background-color : " + curColor);
        ui->lbCurColor->setText(curColor);

        QString curBorderColor =  mainWin->lyricsWidget()->curBorderColor().name();
        QString curBorderOutColor = mainWin->lyricsWidget()->curBorderOutColor().name();
        ui->lbCurBorderColor->setStyleSheet("background-color : " + curBorderColor);
        ui->lbCurBorderColor->setText(curBorderColor);
        ui->lbCurBorderOutColor->setStyleSheet("background-color : " + curBorderOutColor);
        ui->lbCurBorderOutColor->setText(curBorderOutColor);

        int w = mainWin->lyricsWidget()->curBorderWidth();
        int w2 = mainWin->lyricsWidget()->curBorderOutWidth();
        ui->spinCurBorderWidth->setValue(w);
        ui->spinCurBorderOutWidth->setValue(w2);

        connect(ui->spinLint1Y, SIGNAL(valueChanged(int)),
                this, SLOT(onSpinLine1YValueChanged(int)));
        connect(ui->spinLint2Y, SIGNAL(valueChanged(int)),
                this, SLOT(onSpinLine2YValueChanged(int)));
        connect(ui->spinAnmtTime, SIGNAL(valueChanged(int)),
                this, SLOT(onSpinAnmtTimeValueChanged(int)));
        connect(ui->chbLyrAutoSize, SIGNAL(toggled(bool)),
                this, SLOT(onChbLyrAutoSizeToggled(bool)));

        connect(ui->spinTextBorderWidth, SIGNAL(valueChanged(int)),
                this, SLOT(onSpinTextBorderWidthValueChanged(int)));
        connect(ui->spinTextBorderOutWidth, SIGNAL(valueChanged(int)),
                this, SLOT(onSpinTextBorderOutWidthValueChanged(int)));

        connect(ui->spinCurBorderWidth, SIGNAL(valueChanged(int)),
                this, SLOT(onSpinCurBorderWidthValueChanged(int)));
        connect(ui->spinCurBorderOutWidth, SIGNAL(valueChanged(int)),
                this, SLOT(onSpinCurBorderOutWidthValueChanged(int)));
    }


    // Database
    ui->leNCNPath->setText(db->ncnPath());
    if ((db->hnkPath().isEmpty() || !QDir(db->hnkPath()).exists() || db->hnkPath().endsWith("/Songs/HNK")) && !db->ncnPath().isEmpty()) {
        QString autoEmk = QFileInfo(db->ncnPath()).dir().absoluteFilePath("EMK");
        if (QDir(autoEmk).exists()) {
            db->setHNKPath(autoEmk);
            settings->setValue("HNKPath", autoEmk);
        }
    }
    ui->leHNKPath->setText(db->hnkPath());
    ui->leKARPath->setText(db->karPath());
    ui->lbCountSongsValue->setText(QString::number(db->count()) + " เพลง");
    addSongFolderRows();

    if (db->isRunning())
    {
        ui->barUpdateSongs->setMaximum(db->updateCount());
        ui->btnUpdateSongs->setEnabled(false);
        ui->btnNCNPath->setEnabled(false);
        ui->btnHNKPath->setEnabled(false);
        ui->btnKARPath->setEnabled(false);
        ui->lbCountSongsText->setEnabled(false);
        ui->lbCountSongsValue->setEnabled(false);
    }
    else
    {
        ui->lbUpdateText->hide();
        ui->lbUpdateValue->hide();
    }

    connect(db, SIGNAL(updateCountChanged(int)), ui->barUpdateSongs, SLOT(setMaximum(int)));
    connect(db, SIGNAL(updatePositionChanged(int)), ui->barUpdateSongs, SLOT(setValue(int)));
    connect(db, SIGNAL(updateSongNameChanged(QString)), ui->lbUpdateValue, SLOT(setText(QString)));
    connect(db, SIGNAL(finished()), this, SLOT(on_upDbUpdateFinished()));


    // Device
    initDeviceTab();


    { // Synth tab
        MidiSynthesizer *synth =  mainWin->midiPlayer()->midiSynthesizer();

        ui->chbSfLoadAll->setChecked(synth->isLoadAllSoundfont());
        ui->listsfFiles->addItems(synth->soundfontFiles());

        if (synth->equalizer31BandFXs()[0]->isOn())
            ui->btnEq->setIcon(QIcon(":/Icons/circle_green.png"));
        else
            ui->btnEq->setIcon(QIcon(":/Icons/circle_red.png"));

        if (synth->reverbFXs()[0]->isOn())
            ui->btnReverb->setIcon(QIcon(":/Icons/circle_green.png"));
        else
            ui->btnReverb->setIcon(QIcon(":/Icons/circle_red.png"));

        if (synth->chorusFXs()[0]->isOn())
            ui->btnChorus->setIcon(QIcon(":/Icons/circle_green.png"));
        else
            ui->btnChorus->setIcon(QIcon(":/Icons/circle_red.png"));


        connect(ui->sliderSfVolume, SIGNAL(valueChanged(int)),
                   this, SLOT(onSliderSfValueChanged(int)));

        connect(ui->listsfFiles, SIGNAL(currentRowChanged(int)),
                this, SLOT(onListSfCurrentRowChanged(int)));

        connect(ui->chbSfLoadAll, SIGNAL(toggled(bool)),
                this, SLOT(onChbSfLoadAllToggled(bool)));
    }

    createShortcutsTab();
    createPortableTab();
    createBackgroundTab();
    setupModernSidebar();
}

SettingsDialog::~SettingsDialog()
{
    MidiSynthesizer *synth = mainWin->midiPlayer()->midiSynthesizer();

    // setting soundfont volume
    settings->beginWriteArray("SynthSoundfontsVolume");
    for (int i=0; i<ui->listsfFiles->count(); i++) {
        settings->setArrayIndex(i);
        settings->setValue("SoundfontVolume", (int)(synth->soundfontVolume(i) * 100));
    }
    settings->endArray();

    delete settings;
    delete ui;
}

void SettingsDialog::setLabelFontInfo(QFont *font)
{
    QString fFamily = font->family();
    QString fSize = QString::number(font->pointSize());
    QString fStyle = "";

    switch (font->weight()) {
        case QFont::Thin:       fStyle = "Thin";        break;
        case QFont::ExtraLight: fStyle = "ExtraLight";  break;
        case QFont::Light:      fStyle = "Light";       break;
        case QFont::Normal:     fStyle = "Normal";      break;
        case QFont::Medium:     fStyle = "Medium";      break;
        case QFont::DemiBold:   fStyle = "DemiBold";    break;
        case QFont::Bold:       fStyle = "Bold";        break;
        case QFont::ExtraBold:  fStyle = "ExtraBold";   break;
        case QFont::Black:      fStyle = "Black";       break;
    }

    if (font->italic()) fStyle += " Italic";
    if (font->underline()) fStyle += " Underline";
    if (font->strikeOut()) fStyle += " StrikeOut";

    ui->leFont->setText(" " + fFamily + " " + fStyle + " " + fSize);
}

namespace {
// A scroll area that asks for the full height of its content (so a big screen shows everything, as before) but can
// shrink to almost nothing (so a small screen scrolls instead of the dialog growing past the screen edge).
class FitScrollArea : public QScrollArea
{
public:
    explicit FitScrollArea(QWidget *parent = nullptr) : QScrollArea(parent) {}
    QSize sizeHint() const override
    {
        if (QWidget *w = widget())
            return w->sizeHint() + QSize(verticalScrollBar()->sizeHint().width() + 4, 4);
        return QScrollArea::sizeHint();
    }
    QSize minimumSizeHint() const override { return QSize(300, 120); }
};
}

void SettingsDialog::initDeviceTab()
{
    // Midi out device: system/virtual MIDI ports first, the SoundFont synthesizer last
    // (on_cbMidiOut_activated treats the last item as the synthesizer).
    MidiPlayer *player = mainWin->midiPlayer();
    for (QString deviceName : MidiPlayer::midiDevices()) {
        ui->cbMidiOut->addItem(deviceName);
    }
    ui->cbMidiOut->addItem("Midi Synthesizer (SoundFont)");
    int dfd = player->midiOutPortNumber();
    ui->cbMidiOut->setCurrentIndex(dfd == -1 ? ui->cbMidiOut->count() - 1 : dfd);


    // Midi In device
    ui->cbMidiIn->addItem("None");
    for (QString deviceName : MidiPlayer::midiInDevices()) {
        ui->cbMidiIn->addItem(deviceName);
    }
    ui->cbMidiIn->setCurrentIndex(player->midiInPortNumber()+1);


    // Audio devices
    QStringList dvnames = MidiSynthesizer::audioDevices();
    int aSelected = 0;
    for (int i=1; i<dvnames.count(); i++)
    {
        ui->cbAudioOut->addItem(dvnames[i]);
        if (i == player->midiSynthesizer()->defaultDevice())
            aSelected = i-1;
    }
    // ASIO drivers are listed after the normal Windows devices
    const int normalCount = dvnames.count() > 0 ? dvnames.count() - 1 : 0;
    const QStringList asioNames = AsioOutput::devices();
    for (const QString &n : asioNames)
        ui->cbAudioOut->addItem("ASIO: " + n);
    if (player->midiSynthesizer()->asioDevice() >= 0
            && player->midiSynthesizer()->asioDevice() < asioNames.count())
        aSelected = normalCount + player->midiSynthesizer()->asioDevice();
    ui->cbAudioOut->setCurrentIndex(aSelected);


    { // lock drum, snare, bass
        ui->cbLockDrum->addItems(MidiHelper::drumKitNumberNames());
        ui->cbLockSnare->addItems(MidiHelper::snareNumberName());
        ui->cbLockKick->addItems(MidiHelper::kickNumberName());

        QStringList intsNames = MidiHelper::GMInstrumentNumberNames();
        for (int i=32; i<40; i++) {
            ui->cbLockBass->addItem(intsNames[i]);
        }

        ui->cbLockDrum->setCurrentIndex( player->lockDrumNumber() );
        ui->cbLockBass->setCurrentIndex( player->lockBassNumber() - 32 );
        {
            const int si = MidiHelper::snareNumbers().indexOf(player->lockSnareNumber());
            ui->cbLockSnare->setCurrentIndex(si >= 0 ? si : 2);
        }

        ui->cbLockKick->setCurrentIndex(player->lockKickNumber() == 35 ? 0 : 1);

        // check lock or not
        if (player->isLockKick())
            ui->chbLockKick->setChecked(true);
        else
            ui->cbLockKick->setEnabled(false);

        if (player->isLockDrum())
            ui->chbLockDrum->setChecked(true);
        else
            ui->cbLockDrum->setEnabled(false);

        if (player->isLockSnare())
            ui->chbLockSnare->setChecked(true);
        else
            ui->cbLockSnare->setEnabled(false);

        if (player->isLockBass())
            ui->chbLockBass->setChecked(true);
        else
            ui->cbLockBass->setEnabled(false);
    }

    MidiSynthesizer *synth = player->midiSynthesizer();
    ui->chbSynthFloat->setChecked(synth->isUseFloattingPoint());
    ui->chbSynthFx->setChecked(synth->isUseFXRC());
    ui->sliderBuffer->setValue(BASS_GetConfig(BASS_CONFIG_BUFFER));

    connect(ui->chbLockDrum, SIGNAL(toggled(bool)), this, SLOT(onChbLockDrumToggled(bool)));
    connect(ui->chbLockSnare, SIGNAL(toggled(bool)), this, SLOT(onChbLockSnareToggled(bool)));
    connect(ui->chbLockKick, SIGNAL(toggled(bool)), this, SLOT(onChbLockKickToggled(bool)));
    connect(ui->chbLockBass, SIGNAL(toggled(bool)), this, SLOT(onChbLockBassToggled(bool)));

    connect(ui->chbSynthFloat, SIGNAL(toggled(bool)), this, SLOT(onChbFloatPointToggled(bool)));
    connect(ui->chbSynthFx, SIGNAL(toggled(bool)), this, SLOT(onChbUseFXToggled(bool)));
    connect(ui->sliderBuffer, SIGNAL(valueChanged(int)), this, SLOT(onSliderBufferValueChanged(int)));

    // ---- Audio quality -------------------------------------------------------------------------------------
    // Voices, reverb strength, interpolation (sinc by default). Sample rate is fixed at 44.1 kHz.
    if (QVBoxLayout *vl = qobject_cast<QVBoxLayout *>(ui->groupBox_12->parentWidget()->layout()))
    {
        QGroupBox *box = new QGroupBox(QString::fromUtf8("คุณภาพเสียง"), ui->groupBox_12->parentWidget());
        QGridLayout *g = new QGridLayout(box);

        auto pro = [](const QString &t, bool) { return t; };

        QComboBox *cbVoices = new QComboBox(box);
        const int vcs[] = { 256, 500, 750, 1000 };
        for (int n : vcs)
            cbVoices->addItem(pro(QString::number(n), n != 256), n);
        cbVoices->setCurrentIndex(qMax(0, cbVoices->findData(synth->voices())));

        QLabel *note = new QLabel(QString::fromUtf8(
            "ความถี่สูงและค่าความหน่วงต่ำจะเห็นผลเต็มที่เมื่อใช้ ASIO หรือซาวด์การ์ดที่รองรับ"), box);
        note->setWordWrap(true);

        g->addWidget(new QLabel(QString::fromUtf8("จำนวนเสียงสูงสุด (Voices) :"), box), 2, 0);
        g->addWidget(cbVoices, 2, 1);
        QComboBox *cbRv = new QComboBox(box);
        cbRv->addItem(QString::fromUtf8("แบบกระชับ"), false);
        cbRv->addItem(QString::fromUtf8("แบบแรง / หางเสียงยาว"), true);
        cbRv->setCurrentIndex(synth->isReverbStrong() ? 1 : 0);
        g->addWidget(new QLabel(QString::fromUtf8("ความแรงรีเวิร์บของช่อง :"), box), 3, 0);
        g->addWidget(cbRv, 3, 1);
        connect(cbRv, QOverload<int>::of(&QComboBox::activated), this, [this, cbRv, synth](int i) {
            const bool strong = cbRv->itemData(i).toBool();
            synth->setReverbStrong(strong);
            settings->setValue("ReverbStrong", strong);
        });
        QComboBox *cbSinc = new QComboBox(box);
        cbSinc->addItem(QString::fromUtf8("คุณภาพสูง เสียงใส (Sinc)"), true);
        cbSinc->addItem(QString::fromUtf8("แบบเร็ว ประหยัดเครื่อง (Linear)"), false);
        cbSinc->setCurrentIndex(settings->value("SynthSinc", true).toBool() ? 0 : 1);
        g->addWidget(new QLabel(QString::fromUtf8("การปรับระดับเสียงซาวด์ฟอนต์ :"), box), 4, 0);
        g->addWidget(cbSinc, 4, 1);
        connect(cbSinc, QOverload<int>::of(&QComboBox::activated), this, [this, cbSinc, synth](int i) {
            const bool on = cbSinc->itemData(i).toBool();
            synth->setSincInterpolation(PerfMode::sinc(on));     // low-spec mode "low": linear
            settings->setValue("SynthSinc", on);
        });
        QComboBox *cbClear = new QComboBox(box);
        cbClear->addItem(QString::fromUtf8("ปิด (เสียงตามซาวด์ฟอนต์)"), 0);
        cbClear->addItem(QString::fromUtf8("ใสเบา (แนะนำ)"), 1);
        cbClear->addItem(QString::fromUtf8("ใสชัด"), 2);
        cbClear->setCurrentIndex(qBound(0, synth->clearSound(), 2));
        cbClear->setToolTip(QString::fromUtf8("ลดเสียงอู้ย่าน 300 Hz เพิ่มความชัดย่าน 3 kHz และความใสย่านแหลมสูง"));
        g->addWidget(new QLabel(QString::fromUtf8("โหมดเสียงใส :"), box), 5, 0);
        g->addWidget(cbClear, 5, 1);
        connect(cbClear, QOverload<int>::of(&QComboBox::activated), this, [this, cbClear, synth](int i) {
            const int m = cbClear->itemData(i).toInt();
            synth->setClearSound(m);
            settings->setValue("ClearSound", m);
        });
        // low-spec mode (PerfMode.h): auto = the level detected on this PC
        QComboBox *cbPerf = new QComboBox(box);
        cbPerf->addItem(QString::fromUtf8("อัตโนมัติ (ตรวจพบ: %1)").arg(PerfMode::name(PerfMode::detected())), 0);
        cbPerf->addItem(QString::fromUtf8("ปกติ (เต็มความสามารถ)"), 1);
        cbPerf->addItem(QString::fromUtf8("ประหยัด (AI รุ่นเบา, ภาพ 480p, เตรียมล่วงหน้า 2 เพลง)"), 2);
        cbPerf->addItem(QString::fromUtf8("ต่ำมาก (AI 2 เธรด, ภาพ 360p, เตรียม 1 เพลง, Linear)"), 3);
        cbPerf->setCurrentIndex(qBound(0, PerfMode::choice(), 3));
        cbPerf->setToolTip(QString::fromUtf8(
            "ลดงานหนักบนเครื่องสเปกต่ำ: รุ่น AI ตัดเสียงร้อง, จำนวนเพลงที่เตรียมล่วงหน้า, ขนาดภาพ YouTube,\n"
            "การโหลดซาวด์ฟอนต์ทั้งหมดเข้า RAM และการปรับระดับเสียงซาวด์ฟอนต์ (Sinc)"));
        QLabel *perfInfo = new QLabel(box);
        perfInfo->setWordWrap(true);
        perfInfo->setStyleSheet("color: gray;");
        auto showPerf = [perfInfo]() {
            perfInfo->setText(QString::fromUtf8("เครื่องนี้: %1\nใช้อยู่: %2 (มีผลตั้งแต่เพลงถัดไป; โหลดซาวด์ฟอนต์ทั้งหมด: เมื่อเปิดโปรแกรมใหม่)")
                                  .arg(PerfMode::describeThai(PerfMode::spec()), PerfMode::name(PerfMode::level())));
        };
        showPerf();
        g->addWidget(new QLabel(QString::fromUtf8("โหมดเครื่อง :"), box), 6, 0);
        g->addWidget(cbPerf, 6, 1);
        g->addWidget(perfInfo, 7, 0, 1, 2);
        connect(cbPerf, QOverload<int>::of(&QComboBox::activated), this, [this, cbPerf, synth, showPerf](int i) {
            PerfMode::applyChoice(cbPerf->itemData(i).toInt());
            synth->setSincInterpolation(PerfMode::sinc(settings->value("SynthSinc", true).toBool()));
            showPerf();
        });
        auto *sound = new QComboBox(box);
        sound->addItems({tr("ต้นฉบับ (Original)"), tr("ต้นฉบับ + ปรับความดัง (Normalize)"), tr("ปรับเอง (Custom)")});
        sound->setCurrentIndex(mainWin->audioSoundMode);
        g->addWidget(new QLabel(tr("YouTube / วิดีโอ / MP3"), box), 8, 0);
        g->addWidget(sound, 8, 1);
        auto *target = new QComboBox(box);
        for (int db : {-18, -14, -12, -10}) target->addItem(QString("%1 LUFS").arg(db), db);
        target->setCurrentIndex(target->findData(int(mainWin->audioTarget)));
        target->setEnabled(sound->currentIndex() == 1);
        g->addWidget(new QLabel(tr("ความดังเมื่อเลือก Normalize"), box), 9, 0);
        g->addWidget(target, 9, 1);
        connect(sound, QOverload<int>::of(&QComboBox::activated), this, [this,target](int mode) {
            mainWin->setAudioSoundMode(mode);
            target->setEnabled(mode == 1);
        });
        connect(target, QOverload<int>::of(&QComboBox::activated), this, [this,target](int i) {
            mainWin->audioTarget = target->itemData(i).toDouble();
            settings->setValue("AudioTargetLUFS", mainWin->audioTarget);
            mainWin->setAudioSoundMode(mainWin->audioSoundMode);
        });
        auto *hint = new QLabel(tr("เฉพาะโหมดปรับเองใช้ EQ เพลงและเสียงใส เอฟเฟกต์มาสเตอร์ใช้กับ MIDI เท่านั้น ทุกโหมดกันเสียงพีค"), box);
        hint->setWordWrap(true);
        g->addWidget(hint, 10, 0, 1, 2);
        g->addWidget(note, 11, 0, 1, 2);
        g->setColumnStretch(1, 1);
        vl->insertWidget(vl->indexOf(ui->groupBox_12) + 1, box);
        ui->groupBox_12->setVisible(false);   // "Midi Synthesizer" box (32-bit float, effects, latency) is not shown any more; the latency lives in the audio device panel

        connect(cbVoices, QOverload<int>::of(&QComboBox::activated), this, [this, cbVoices, synth](int i) {
            const int n = cbVoices->itemData(i).toInt();
            synth->setVoices(n);
            settings->setValue("SynthVoices", n);
        });
    }

    // ---- Audio device panel: device type / output / test / active output channels / sample rate / buffer size ----
    if (QVBoxLayout *dvl = qobject_cast<QVBoxLayout *>(ui->groupBox_12->parentWidget()->layout()))
    {
        QWidget *host = ui->groupBox_12->parentWidget();
        QGroupBox *dev = new QGroupBox(QString::fromUtf8("อุปกรณ์เสียง (Audio device)"), host);
        QGridLayout *dg = new QGridLayout(dev);

        QComboBox *cbType = new QComboBox(dev);
        QComboBox *cbOut = new QComboBox(dev);
        QPushButton *btnTest = new QPushButton(tr("ทดสอบเสียง"), dev);
        QFrame *chFrame = new QFrame(dev);
        chFrame->setFrameShape(QFrame::StyledPanel);
        QVBoxLayout *chLay = new QVBoxLayout(chFrame);
        chLay->setContentsMargins(6, 4, 6, 4);
        chLay->setSpacing(2);
        QComboBox *cbSr = new QComboBox(dev);
        QComboBox *cbBuf = new QComboBox(dev);
        QCheckBox *cbSplit = new QCheckBox(QString::fromUtf8("แยกลำโพงตามแทรก (ASIO): หน้า → 1+2, หลัง → 3+4, กลาง/ซับ → 5+6, ข้าง → 7+8"), dev);
        cbSplit->setToolTip(QString::fromUtf8("ส่งตำแหน่งลำโพงที่ตั้งไว้ในแต่ละแทรก (เมนูแยกลำโพง) ออกเป็นคู่เอาต์พุตของการ์ดเสียง ต้องมีเอาต์พุตอย่างน้อย 4 ช่อง\n"
                                                "เมื่อเปิดใช้ ตัวเลือก Active output channels ด้านบนจะไม่ถูกใช้"));
        QLabel *note = new QLabel(dev);
        note->setWordWrap(true);
        cbOut->setMinimumWidth(260);
        btnTest->setToolTip(QString::fromUtf8("เล่นโน้ตทดสอบสั้นๆ ผ่านเอาต์พุตที่เลือก (ใช้ได้เมื่อเพลงหยุดเล่นอยู่)"));

        dg->addWidget(new QLabel(QStringLiteral("Audio device type:"), dev), 0, 0, Qt::AlignRight | Qt::AlignVCenter);
        dg->addWidget(cbType, 0, 1, 1, 2);
        dg->addWidget(new QLabel(QStringLiteral("Output:"), dev), 1, 0, Qt::AlignRight | Qt::AlignVCenter);
        dg->addWidget(cbOut, 1, 1);
        dg->addWidget(btnTest, 1, 2);
        dg->addWidget(new QLabel(QStringLiteral("Active output channels:"), dev), 2, 0, Qt::AlignRight | Qt::AlignTop);
        dg->addWidget(chFrame, 2, 1, 1, 2);
        {   // the sample rate is fixed at 44.1 kHz: the box stays hidden (its code still keeps the ASIO driver in step)
            QLabel *lbSr = new QLabel(QStringLiteral("Sample rate:"), dev);
            lbSr->setVisible(false);
            cbSr->setVisible(false);
            dg->addWidget(lbSr, 3, 0, Qt::AlignRight | Qt::AlignVCenter);
            dg->addWidget(cbSr, 3, 1, 1, 2);
        }
        dg->addWidget(new QLabel(QStringLiteral("Audio buffer size:"), dev), 4, 0, Qt::AlignRight | Qt::AlignVCenter);
        dg->addWidget(cbBuf, 4, 1, 1, 2);
        dg->addWidget(cbSplit, 5, 0, 1, 3);
        dg->addWidget(note, 6, 0, 1, 3);
        dg->setColumnStretch(1, 1);
        dvl->insertWidget(dvl->indexOf(ui->groupBox_12), dev);

        // the old single controls (output list, latency slider) are replaced by this panel
        ui->label_7->setVisible(false);
        ui->cbAudioOut->setVisible(false);
        // (the latency slider stays: drag it for any value, the Buffer size list above follows it)

        auto normalCount = []() { return qMax(0, MidiSynthesizer::audioDevices().count() - 1); };

        // -------- fill every control from the real state of the synth / ASIO driver --------
        auto refreshFn = std::make_shared<std::function<void()>>();
        auto refresh = [refreshFn]() { (*refreshFn)(); };
        *refreshFn = [=]() {
            const bool isAsio = synth->asioDevice() >= 0;
            const QStringList asioNames = AsioOutput::devices();
            const QStringList winNames = MidiSynthesizer::audioDevices();
            {
                QSignalBlocker b1(cbType), b2(cbOut);
                cbType->clear();
                cbType->addItem(QStringLiteral("Windows Audio"), 0);
                if (!asioNames.isEmpty())
                    cbType->addItem(QStringLiteral("ASIO"), 1);
                cbType->setCurrentIndex(isAsio && cbType->count() > 1 ? 1 : 0);
                cbOut->clear();
                if (isAsio) {
                    for (const QString &n : asioNames) cbOut->addItem(n);
                    cbOut->setCurrentIndex(qBound(0, synth->asioDevice(), qMax(0, cbOut->count() - 1)));
                } else {
                    for (int i = 1; i < winNames.count(); i++) cbOut->addItem(winNames[i]);
                    cbOut->setCurrentIndex(qBound(0, synth->defaultDevice() - 1, qMax(0, cbOut->count() - 1)));
                }
            }

            // active output channels (ASIO: every stereo pair of the driver; Windows: the device's own stereo out)
            while (QLayoutItem *it = chLay->takeAt(0)) {
                if (QWidget *w = it->widget()) w->deleteLater();
                delete it;
            }
            const int outs = isAsio ? AsioOutput::outputCount() : 0;
            if (outs >= 2) {
                const unsigned mask = AsioOutput::pairMask();
                for (int pr = 0; pr < outs / 2; pr++) {
                    QCheckBox *c = new QCheckBox(QStringLiteral("Output channel %1 + %2").arg(2 * pr + 1).arg(2 * pr + 2), chFrame);
                    c->setChecked(pr == 0 ? ((mask & 1u) || mask == 0) : ((mask >> pr) & 1u));
                    chLay->addWidget(c);
                    QObject::connect(c, &QCheckBox::toggled, dev, [=](bool) {
                        unsigned m = 0;
                        int n = 0;
                        QList<QCheckBox *> boxes = chFrame->findChildren<QCheckBox *>();
                        for (int i = 0; i < boxes.count(); i++)
                            if (boxes[i]->isChecked()) { m |= (1u << i); n++; }
                        if (n == 0) {                    // at least one pair must stay on
                            QSignalBlocker bb(c);
                            c->setChecked(true);
                            return;
                        }
                        if (m == AsioOutput::pairMask())
                            return;
                        AsioOutput::setPairMask(m);
                        settings->setValue("AsioPairMask", m);
                        mainWin->stop();
                        if (synth->isOpened()) { synth->close(); synth->open(); }
                        if (synth->asioDevice() < 0)
                            QMessageBox::warning(this, tr("ASIO"), tr("Could not start this ASIO driver. The normal output device is used instead.")
                                                 + QStringLiteral("\n") + synth->asioError());
                        settings->setValue("AsioDevice", synth->asioDevice());
                        // rebuild the panel after this click has finished
                        QTimer::singleShot(0, dev, [refresh]() { refresh(); });
                    });
                }
                chFrame->setEnabled(true);
            } else {
                QCheckBox *c = new QCheckBox(QStringLiteral("Output channel 1 + 2"), chFrame);
                c->setChecked(true);
                c->setEnabled(false);
                chLay->addWidget(c);
                c->setToolTip(QString::fromUtf8("Windows Audio ใช้ช่องสเตอริโอของอุปกรณ์เอง — เลือกช่องได้เมื่อใช้ ASIO"));
            }

            // speaker split: ASIO with 4+ output channels only; the pair list above is not used while it is on
            {
                QSignalBlocker bs(cbSplit);
                const bool canSplit = isAsio && AsioOutput::outputCount() >= 4;
                cbSplit->setEnabled(canSplit || AsioOutput::speakerSplit());
                cbSplit->setChecked(AsioOutput::speakerSplit());
                chFrame->setEnabled(!(AsioOutput::speakerSplit() && AsioOutput::splitChannels() > 0));
            }

            // sample rate
            {
                QSignalBlocker b(cbSr);
                cbSr->clear();
                const int rates[] = { 44100, 48000, 88200, 96000 };
                for (int r : rates) {
                    if (isAsio && AsioOutput::outputCount() > 0 && r != synth->sampleRateHz() && !AsioOutput::rateSupported(r))
                        continue;       // the driver says it cannot run at this rate
                    cbSr->addItem(QString::number(r) + QStringLiteral(" Hz") + QString(), r);
                }
                cbSr->setCurrentIndex(qMax(0, cbSr->findData(synth->sampleRateHz())));
            }

            // buffer size
            {
                QSignalBlocker b(cbBuf);
                cbBuf->clear();
                int rate = isAsio ? AsioOutput::currentRate() : synth->sampleRateHz();
                if (rate < 8000) rate = synth->sampleRateHz() > 0 ? synth->sampleRateHz() : 44100;
                auto label = [rate](int samples) {
                    return QStringLiteral("%1 samples (%2 ms)").arg(samples).arg(samples * 1000.0 / rate, 0, 'f', 1);
                };
                int mn, mx, pref, gran;
                if (isAsio && AsioOutput::bufferInfo(mn, mx, pref, gran)) {
                    cbBuf->addItem(QStringLiteral("Driver default: ") + label(pref), 0);
                    const int cand[] = { 32, 64, 96, 128, 192, 240, 256, 384, 480, 512, 768, 960, 1024, 1536, 2048, 4096 };
                    for (int v : cand) {
                        if (v < mn || v > mx || v == pref) continue;
                        bool okSize = true;
                        if (gran == -1) okSize = (v & (v - 1)) == 0;                  // powers of two only
                        else if (gran > 0) okSize = ((v - mn) % gran) == 0;
                        else okSize = false;                                          // fixed size driver
                        if (okSize) cbBuf->addItem(label(v), v);
                    }
                    cbBuf->setCurrentIndex(qMax(0, cbBuf->findData(AsioOutput::bufferSize())));
                    cbBuf->setEnabled(cbBuf->count() > 1);
                } else {
                    const int msList[] = { 10, 20, 30, 40, 50, 60, 80, 100, 150, 200, 300, 500 };
                    const int cur = ui->sliderBuffer->value();
                    bool found = false;
                    for (int ms : msList) {
                        cbBuf->addItem(label(ms * rate / 1000) + QString(), ms);
                        if (ms == cur) found = true;
                    }
                    if (!found) cbBuf->addItem(label(cur * rate / 1000), cur);
                    cbBuf->setCurrentIndex(qMax(0, cbBuf->findData(cur)));
                    cbBuf->setEnabled(true);
                }
            }

            note->setText(isAsio
                ? (AsioOutput::speakerSplit()
                    ? QString::fromUtf8("ASIO: โหมดแยกลำโพง — แต่ละแทรกออกตามตำแหน่งที่ตั้งไว้ (หน้า 1+2, หลัง 3+4, กลาง/ซับ 5+6, ข้าง 7+8)  •  ถ้าไม่มีเสียง ตรวจว่าเปิดช่องเอาต์พุตของไดรเวอร์แล้ว")
                    : QString::fromUtf8("ASIO: เสียงหลักถูกส่งไปทุกคู่ช่องที่ติ๊กไว้  •  ถ้าไม่มีเสียง ตรวจว่าเปิดช่องเอาต์พุตของไดรเวอร์แล้ว (เช่น ASIO4ALL)"))
                : QString::fromUtf8("Windows Audio  •  ต้องการความหน่วงต่ำมาก ให้เลือกชนิดอุปกรณ์เป็น ASIO"));
        };

        // -------- switching output --------
        auto applyOutput = [=](bool asio, int k) {
            const int target = asio ? normalCount() + k : k;
            if (target < 0 || target >= ui->cbAudioOut->count())
                return;
            QSignalBlocker bl(ui->cbAudioOut);
            ui->cbAudioOut->setCurrentIndex(target);
            on_cbAudioOut_activated(target);          // the proven path: stops playback, rebuilds the synth on the device
            if (asio && synth->asioDevice() >= 0)
                settings->setValue("AsioLastDevice", synth->asioDevice());
        };

        auto busy = std::make_shared<bool>(false);       // ignore clicks while a driver is being switched
        connect(cbType, QOverload<int>::of(&QComboBox::activated), this, [=](int i) {
            if (*busy) return;
            *busy = true;
            struct Rel { std::shared_ptr<bool> b; ~Rel() { *b = false; } } rel{busy};
            const bool asio = cbType->itemData(i).toInt() == 1;
            if (asio) {
                // try the last used driver first, then the others: the first one in the list is often a driver that
                // cannot start on this PC (not installed for this bit-ness, device unplugged, busy ...)
                const int n = AsioOutput::devices().count();
                int k = settings->value("AsioLastDevice", 0).toInt();
                if (k < 0 || k >= n) k = 0;
                mainWin->stop();
                bool ok = false;
                QString why;
                for (int t = 0; t < n && !ok; t++) {
                    const int idx = (k + t) % n;
                    ok = synth->setAsioDevice(idx);
                    if (!ok) why = synth->asioError();
                }
                settings->setValue("AsioDevice", synth->asioDevice());
                if (ok) {
                    settings->setValue("AsioLastDevice", synth->asioDevice());
                } else {
                    QMessageBox::warning(this, tr("ASIO"),
                        tr("Could not start any ASIO driver. The normal output device is used instead.")
                        + (why.isEmpty() ? QString() : QStringLiteral("\n") + why));
                }
            } else {
                applyOutput(false, qBound(0, synth->defaultDevice() - 1, qMax(0, normalCount() - 1)));
            }
            refresh();
        });
        connect(cbOut, QOverload<int>::of(&QComboBox::activated), this, [=](int k) {
            if (*busy) return;
            *busy = true;
            struct Rel { std::shared_ptr<bool> b; ~Rel() { *b = false; } } rel{busy};
            applyOutput(synth->asioDevice() >= 0 || cbType->currentData().toInt() == 1, k);
            refresh();
        });
        connect(cbSplit, &QCheckBox::clicked, this, [=](bool on) {
            if (on == AsioOutput::speakerSplit())
                return;
            AsioOutput::setSpeakerSplit(on);
            settings->setValue("AsioSpeakerSplit", on);
            mainWin->stop();
            if (synth->asioDevice() >= 0 && synth->isOpened()) {     // restart the ASIO feed with / without the split
                synth->close();
                synth->open();
                if (synth->asioDevice() < 0)
                    QMessageBox::warning(this, tr("ASIO"), tr("Could not start this ASIO driver. The normal output device is used instead.")
                                         + QStringLiteral("\n") + synth->asioError());
                settings->setValue("AsioDevice", synth->asioDevice());
            }
            QTimer::singleShot(0, dev, [refresh]() { refresh(); });
        });

        // -------- test note --------
        connect(btnTest, &QPushButton::clicked, this, [=]() {
            if (!synth->isOpened()) {
                QMessageBox::information(this, tr("ทดสอบเสียง"), QString::fromUtf8("ยังไม่ได้เปิดอุปกรณ์เสียง"));
                return;
            }
            if (!mainWin->midiPlayer()->isPlayerStopped()) {
                QMessageBox::information(this, tr("ทดสอบเสียง"), QString::fromUtf8("เพลงกำลังเล่นอยู่ — ฟังเสียงจากเพลงได้เลย หรือหยุดเพลงก่อนกดทดสอบเสียง"));
                return;
            }
            synth->sendNoteOn(0, 72, 100);
            QTimer::singleShot(700, [synth]() { synth->sendNoteOff(0, 72, 0); });
        });

        // -------- sample rate / buffer --------
        connect(cbSr, QOverload<int>::of(&QComboBox::activated), this, [=](int i) {
            const int hz = cbSr->itemData(i).toInt();
            if (!mainWin->midiPlayer()->isPlayerStopped())
                mainWin->stop();
            synth->setSampleRate(hz);
            settings->setValue("SynthSampleRate", hz);
            refresh();
        });
        connect(cbBuf, QOverload<int>::of(&QComboBox::activated), this, [=](int i) {
            const int v = cbBuf->itemData(i).toInt();
            if (synth->asioDevice() >= 0 && AsioOutput::outputCount() > 0) {
                AsioOutput::setBufferSize(v);
                settings->setValue("AsioBufferSamples", v);
                mainWin->stop();
                if (synth->isOpened()) { synth->close(); synth->open(); }
                if (synth->asioDevice() < 0)
                    QMessageBox::warning(this, tr("ASIO"), tr("Could not start this ASIO driver. The normal output device is used instead.")
                                         + QStringLiteral("\n") + synth->asioError());
                settings->setValue("AsioDevice", synth->asioDevice());
            } else {
                ui->sliderBuffer->setValue(v);          // the existing latency code (re-open of the synth)
            }
            refresh();
        });
        // the latency slider (kept) moves the Buffer size list along
        connect(ui->sliderBuffer, &QSlider::valueChanged, this, [refresh](int) {
            QTimer::singleShot(0, [refresh]() { refresh(); });
        });

        refresh();
    }

    // Auto hide of the mixer while the karaoke program is used
    if (QVBoxLayout *vl2 = qobject_cast<QVBoxLayout *>(ui->tab_4->layout()))
    {
        QGroupBox *ah = new QGroupBox(QString::fromUtf8("ซ่อนมิกเซอร์อัตโนมัติ (Auto hide)"), ui->tab_4);
        QGridLayout *g = new QGridLayout(ah);
        QCheckBox *chOn = new QCheckBox(QString::fromUtf8("ซ่อนมิกเซอร์เมื่อใช้งานโปรแกรมคาราโอเกะ (คลิก/พิมพ์ในโปรแกรมคาราโอเกะ)"), ah);
        QDoubleSpinBox *spDelay = new QDoubleSpinBox(ah);
        spDelay->setRange(0.5, 60.0);
        spDelay->setSingleStep(0.5);
        spDelay->setDecimals(1);
        spDelay->setSuffix(QString::fromUtf8(" วินาที"));
        QLineEdit *edProg = new QLineEdit(ah);
        edProg->setPlaceholderText(QString::fromUtf8("เช่น karaoke.exe หรือส่วนของชื่อหน้าต่าง (เว้นว่าง = ทุกโปรแกรม)"));
        QLabel *note = new QLabel(QString::fromUtf8(
            "เมื่อเลิกใช้งาน (ไม่มีการพิมพ์/คลิก) หรือสลับไปโปรแกรมอื่น มิกเซอร์จะกลับมาเองหลังเวลาหน่วงที่ตั้งไว้ "
            "แยกหลายชื่อด้วย ; ได้"), ah);
        note->setWordWrap(true);
        g->addWidget(chOn, 0, 0, 1, 2);
        g->addWidget(new QLabel(QString::fromUtf8("หน่วงเวลาก่อนมิกเซอร์กลับมา :"), ah), 1, 0, Qt::AlignRight | Qt::AlignVCenter);
        {   // the theme hides the spin box arrows: explicit - / + buttons next to the value
            QWidget *dw = new QWidget(ah);
            QHBoxLayout *dh = new QHBoxLayout(dw);
            dh->setContentsMargins(0, 0, 0, 0);
            QPushButton *bm = new QPushButton(QString(QChar(0x2212)), dw);
            QPushButton *bp = new QPushButton(QStringLiteral("+"), dw);
            bm->setFixedSize(32, 26);
            bp->setFixedSize(32, 26);
            spDelay->setButtonSymbols(QAbstractSpinBox::NoButtons);
            spDelay->setMinimumWidth(110);
            dh->addWidget(bm);
            dh->addWidget(spDelay);
            dh->addWidget(bp);
            dh->addStretch(1);
            connect(bm, &QPushButton::clicked, this, [spDelay]() { spDelay->setValue(spDelay->value() - 0.5); });
            connect(bp, &QPushButton::clicked, this, [spDelay]() { spDelay->setValue(spDelay->value() + 0.5); });
            g->addWidget(dw, 1, 1, Qt::AlignLeft);
        }
        g->addWidget(new QLabel(QString::fromUtf8("โปรแกรมคาราโอเกะ :"), ah), 2, 0, Qt::AlignRight | Qt::AlignVCenter);
        g->addWidget(edProg, 2, 1);
        g->addWidget(note, 3, 0, 1, 2);
        g->setColumnStretch(1, 1);

        chOn->setChecked(settings->value("MixerAutoHide", false).toBool());
        spDelay->setValue(settings->value("MixerAutoHideDelay", 3.0).toDouble());
        edProg->setText(settings->value("MixerAutoHideProgram", "").toString());
        spDelay->setEnabled(chOn->isChecked());
        edProg->setEnabled(chOn->isChecked());

        auto apply = [this, chOn, spDelay, edProg]() {
            settings->setValue("MixerAutoHide", chOn->isChecked());
            settings->setValue("MixerAutoHideDelay", spDelay->value());
            settings->setValue("MixerAutoHideProgram", edProg->text().trimmed());
            settings->sync();
            mainWin->setMixerAutoHide(chOn->isChecked(), spDelay->value(), edProg->text().trimmed());
        };
        connect(chOn, &QCheckBox::toggled, this, [=](bool on) { spDelay->setEnabled(on); edProg->setEnabled(on); apply(); });
        connect(spDelay, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [=](double) { apply(); });
        connect(edProg, &QLineEdit::editingFinished, this, [=]() { apply(); });
        int at = vl2->count();
        if (at > 0 && vl2->itemAt(at - 1)->spacerItem())
            --at;                                   // keep the trailing spacer at the bottom
        vl2->insertWidget(at, ah);
    }

    // The device tab got taller (Audio device panel): put its content in a scroll area so the settings window can
    // never be taller than the screen (small / high-DPI laptops); a big screen still shows everything at once.
    if (QVBoxLayout *oldLay = qobject_cast<QVBoxLayout *>(ui->tab_4->layout()))
    {
        QWidget *inner = new QWidget;
        inner->setObjectName(QStringLiteral("settingsPageInner"));
        QVBoxLayout *nl = new QVBoxLayout(inner);
        int ml, mt, mr, mb;
        oldLay->getContentsMargins(&ml, &mt, &mr, &mb);
        nl->setContentsMargins(ml, mt, mr, mb);
        nl->setSpacing(oldLay->spacing());
        while (oldLay->count() > 0)
            nl->addItem(oldLay->takeAt(0));
        delete oldLay;
        // QLayout::addItem does not reparent: move every widget of the moved items into 'inner' (else they stay
        // children of the tab, hidden behind the scroll area -> blank page).
        {
            std::function<void(QLayout *)> reparent = [&](QLayout *l) {
                for (int i = 0; i < l->count(); ++i)
                {
                    QLayoutItem *it = l->itemAt(i);
                    if (QWidget *w = it->widget())
                    {
                        w->setParent(inner);
                        w->show();
                    }
                    else if (QLayout *sub = it->layout())
                        reparent(sub);
                }
            };
            reparent(nl);
        }

        FitScrollArea *sa = new FitScrollArea(ui->tab_4);
        sa->viewport()->setObjectName(QStringLiteral("settingsViewport"));
        sa->viewport()->setAutoFillBackground(false);
        sa->setWidgetResizable(true);
        sa->setFrameShape(QFrame::NoFrame);
        sa->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        sa->setWidget(inner);
        inner->show();
        QVBoxLayout *tl = new QVBoxLayout(ui->tab_4);
        tl->setContentsMargins(0, 0, 0, 0);
        tl->addWidget(sa);
    }

    // Player edition: the karaoke-player tabs (playlist, lyrics, song database,
    // background) are used again, so all tabs stay.
}

void SettingsDialog::on_chbRemoveFromList_toggled(bool checked)
{
    settings->setValue("RemoveFromPlaylist", checked);
    mainWin->setRemoveFromPlaylist(checked);
}

void SettingsDialog::on_chbAutoPlaynext_toggled(bool checked)
{
    settings->setValue("AutoPlayNext", checked);
    mainWin->setAutoPlayNext(checked);
}

void SettingsDialog::onSpinSearchValueChanged(int i)
{
    settings->setValue("SearchTimeout", i);
    mainWin->setSearchTimeout(i);
}

void SettingsDialog::onSpinPlaylistValueChanged(int i)
{
    settings->setValue("PlaylistTimeout", i);
    mainWin->setPlaylistTimeout(i);
}

void SettingsDialog::onRadioBgColorToggled(bool checked)
{
    if (checked) {
        ui->lbBgColorN->setEnabled(true);
        ui->lbBgColor->setEnabled(true);
        ui->btnBgColor->setEnabled(true);

        ui->lbBgImgN->setEnabled(false);
        ui->btnBgImg->setEnabled(false);
        ui->leBgImgPath->setEnabled(false);

        settings->setValue("BackgroundType", Background::Color);
        mainWin->backgroundWidget()->setBackgroundType(Background::Color);
        if (mainWin->secondMonitorDlg() != nullptr)
            mainWin->secondMonitorDlg()->backgroundWidget()->setBackgroundType(Background::Color);
    }
}

void SettingsDialog::onRadioBgImgToggled(bool checked)
{
    if (checked) {
        ui->lbBgImgN->setEnabled(true);
        ui->btnBgImg->setEnabled(true);
        ui->leBgImgPath->setEnabled(true);

        ui->lbBgColorN->setEnabled(false);
        ui->lbBgColor->setEnabled(false);
        ui->btnBgColor->setEnabled(false);

        settings->setValue("BackgroundType", Background::Image);
        mainWin->backgroundWidget()->setBackgroundType(Background::Image);
        if (mainWin->secondMonitorDlg() != nullptr)
            mainWin->secondMonitorDlg()->backgroundWidget()->setBackgroundType(Background::Image);
    }
}

void SettingsDialog::on_btnBgColor_clicked()
{
    QColor lC(ui->lbBgColor->text());
    QColor color = QColorDialog::getColor(lC, this, "Select Color",
                                          QColorDialog::DontUseNativeDialog);
    if (color.isValid()) {
        settings->setValue("BackgroundColor", color.name());
        ui->lbBgColor->setText(color.name());
        ui->lbBgColor->setStyleSheet("background-color : " + color.name());
        mainWin->backgroundWidget()->setBackgroundColor(color);
        if (mainWin->secondMonitorDlg() != nullptr)
            mainWin->secondMonitorDlg()->backgroundWidget()->setBackgroundColor(color);
    }
}

void SettingsDialog::on_btnBgImg_clicked()
{
    //QStringList filters;
    //filters << "Image files (*.png *.PNG *.jpg *.JPG)";
    QString f = QFileDialog::getOpenFileName(this, "Select File", Utils::LAST_OPEN_DIR,
                                             "Image files (*.png *.PNG *.jpg *.JPG)");
    if (f != "") {
        settings->setValue("BackgroundImage", f);
        ui->leBgImgPath->setText(f);
        mainWin->backgroundWidget()->setBackgroundImage(f);
        if (mainWin->secondMonitorDlg() != nullptr)
            mainWin->secondMonitorDlg()->backgroundWidget()->setBackgroundImage(f);

        Utils::LAST_OPEN_DIR = QFileInfo(f).dir().absolutePath();//QDir().absoluteFilePath(f);
    }
}

void SettingsDialog::on_chbAutoCheckUpdate_toggled(bool checked)
{
    ui->lbUpdateInterval->setEnabled(checked);
    ui->spinUpdateInterval->setEnabled(checked);
    settings->setValue("Update/Auto", checked);
}

void SettingsDialog::onSpinUpdateValueChanged(int value)
{
    settings->setValue("Update/IntervalHours", value);
}

void SettingsDialog::on_btnNCNPath_clicked()
{
    QString path = QFileDialog::getExistingDirectory(this, tr("เลือกที่เก็บไฟล์เพลง NCN"), Utils::LAST_OPEN_DIR,
                                                    QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);

    if (path == "")
        return;

    Utils::LAST_OPEN_DIR = path;

    if (db->isNCNPath(path)) {
        settings->setValue("NCNPath", path);
        ui->leNCNPath->setText(path);
        db->setNcnPath(path);
    } else {
        QString title = tr("ที่เก็บเพลงไม่ถูกต้อง");
        QString msg = tr("ต้องมีโฟลเดอร์ Cursor, Lyrics, และ Song อยู่ในที่เก็บเพลง");
        QMessageBox::information(this, title, msg, QMessageBox::Ok);
    }

}

void SettingsDialog::on_btnHNKPath_clicked()
{
    QString path = QFileDialog::getExistingDirectory(
                this, tr("เลือกที่เก็บไฟล์เพลง EMK"), Utils::LAST_OPEN_DIR,
                QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);

    if (path == "")
        return;

    Utils::LAST_OPEN_DIR = path;

    ui->leHNKPath->setText(path);
    db->setHNKPath(path);
    settings->setValue("HNKPath", path);
}

void SettingsDialog::on_btnKARPath_clicked()
{
    QString path = QFileDialog::getExistingDirectory(
                this, tr("เลือกที่เก็บไฟล์เพลง KAR"), Utils::LAST_OPEN_DIR,
                QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);

    if (path == "")
        return;

    Utils::LAST_OPEN_DIR = path;

    ui->leKARPath->setText(path);
    db->setKarPath(path);
    settings->setValue("KARPath", path);
}

// ---- "ฐานข้อมูลเพลง": every song folder on one page

void SettingsDialog::addSongFolderRows()
{
    ui->label_22->setText(tr("EMK / HNK :"));
    ui->label_25->setText(tr("KAR / MIDI :"));

    struct Row {
        QString label, title;
        QLineEdit **edit;
        QString path;
    };
    const Row rows[] = {
        { tr("SIB :"), tr("เลือกที่เก็บไฟล์เพลง SIB"), &leSIBPath, db->sibPath() },
        { tr("วิดีโอ :"), tr("เลือกที่เก็บวิดีโอคาราโอเกะ"), &leVideoPath, db->videoPath() },
        { tr("เพลงเสียง :"), tr("เลือกที่เก็บเพลงเสียง (MP3 / WAV / FLAC / M4A ...)"), &leAudioPath, db->mp3Path() },
    };
    int r = ui->gridLayout->rowCount();
    for (const Row &row : rows) {
        QLabel *lb = new QLabel(row.label);
        QLineEdit *le = new QLineEdit(QDir::fromNativeSeparators(row.path));
        QPushButton *b = new QPushButton(QStringLiteral("..."));
        b->setMinimumSize(ui->btnKARPath->minimumSize());
        b->setMaximumSize(ui->btnKARPath->maximumSize());
        b->setSizePolicy(ui->btnKARPath->sizePolicy());
        ui->gridLayout->addWidget(lb, r, 0);
        ui->gridLayout->addWidget(le, r, 1);
        ui->gridLayout->addWidget(b, r, 2);
        ++r;
        *row.edit = le;
        folderButtons << b;
        const QString title = row.title;
        connect(b, &QPushButton::clicked, this, [this, le, title]() {
            const QString path = QFileDialog::getExistingDirectory(this, title,
                    le->text().isEmpty() ? Utils::LAST_OPEN_DIR : le->text(),
                    QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
            if (path.isEmpty())
                return;
            Utils::LAST_OPEN_DIR = path;
            le->setText(QDir::fromNativeSeparators(path));
            saveSongFolders();
            markMissingFolders();
        });
        connect(le, &QLineEdit::editingFinished, this, [this]() {
            saveSongFolders();
            markMissingFolders();
        });
    }
    folderButtons << ui->btnNCNPath << ui->btnHNKPath << ui->btnKARPath;
    for (QLineEdit *le : { ui->leNCNPath, ui->leHNKPath, ui->leKARPath })
        connect(le, &QLineEdit::textChanged, this, [this]() { markMissingFolders(); });

    lbMissingFolders = new QLabel;
    lbMissingFolders->setWordWrap(true);
    lbMissingFolders->setStyleSheet("color: #f87171;");
    ui->verticalLayout_10->addWidget(lbMissingFolders);

    QLabel *duplicateInfo = new QLabel(QString::fromUtf8(
        "<b>หมายเหตุ — ระบบตรวจสอบเพลงซ้ำ:</b> เพลงซ้ำ = ชื่อเพลง ชื่อศิลปิน คีย์ และขนาดไฟล์ตรงกันทั้งหมด<br>"
        "<span style='color: #94a3b8;'>ระบบจะเก็บเพลงที่มีรหัสสั้นที่สุด · ไฟล์ต้นฉบับในฮาร์ดดิสก์ไม่ถูกลบ</span>"
    ), this);
    duplicateInfo->setWordWrap(true);
    duplicateInfo->setStyleSheet("background-color: #162032; border: 1px solid #1e293b; border-radius: 6px; padding: 10px 14px; color: #38bdf8; font-size: 10.5pt; margin-top: 6px;");
    ui->verticalLayout_10->addWidget(duplicateInfo);

    // the songs per type, under "จำนวนเพลงทั้งหมด"
    lbCountByType = new QLabel;
    lbCountByType->setWordWrap(true);
    for (int i = 0; i < ui->verticalLayout_11->count(); ++i)
        if (ui->verticalLayout_11->itemAt(i)->layout() == ui->horizontalLayout_3) {
            ui->verticalLayout_11->insertWidget(i + 1, lbCountByType);
            break;
        }

    markMissingFolders();
    showCountByType();
}

void SettingsDialog::saveSongFolders()
{
    if (leSIBPath) {
        db->setSibPath(leSIBPath->text().trimmed());
        settings->setValue("SIBPath", leSIBPath->text().trimmed());
    }
    if (leVideoPath) {
        db->setVideoPath(leVideoPath->text().trimmed());
        settings->setValue("VideoPath", leVideoPath->text().trimmed());
    }
    if (leAudioPath) {
        db->setMp3Path(leAudioPath->text().trimmed());
        settings->setValue("MP3Path", leAudioPath->text().trimmed());
    }
}

// a folder that is set but not on this computer (another PC, an unplugged drive): red, and said in words
void SettingsDialog::markMissingFolders()
{
    struct F { QLineEdit *le; QString name; };
    const F folders[] = {
        { ui->leNCNPath, "NCN" }, { ui->leHNKPath, "EMK / HNK" }, { ui->leKARPath, "KAR / MIDI" },
        { leSIBPath, "SIB" }, { leVideoPath, tr("วิดีโอ") }, { leAudioPath, tr("เพลงเสียง") },
    };
    QStringList missing;
    for (const F &f : folders) {
        if (!f.le)
            continue;
        const QString p = f.le->text().trimmed();
        const bool bad = !p.isEmpty() && !QDir(p).exists();
        f.le->setStyleSheet(bad ? "QLineEdit { color: #fca5a5; border: 1px solid #ef4444; background-color: #2a0f14; }" : QString());
        f.le->setToolTip(bad ? tr("ไม่พบโฟลเดอร์นี้ในเครื่อง") : QString());
        if (bad)
            missing << f.name;
    }
    if (!lbMissingFolders)
        return;
    lbMissingFolders->setText(missing.isEmpty() ? QString()
            : tr("ไม่พบโฟลเดอร์ %1 ในเครื่องนี้: กด \"ปรับปรุง\" จะข้ามชนิดนี้ไป และเพลงชนิดนี้ที่มีในคลังยังอยู่ครบ")
                  .arg(missing.join(", ")));
    lbMissingFolders->setVisible(!missing.isEmpty());
}

void SettingsDialog::showCountByType()
{
    if (!lbCountByType)
        return;
    const QMap<QString, int> n = db->countByType();
    const QList<QPair<QString, QString>> order = {
        { "NCN", "NCN" }, { "EMK", "EMK" }, { "HNK", "HNK" }, { "SIB", "SIB" }, { "KAR", "KAR / MIDI" },
        { "VIDEO", tr("วิดีโอ") }, { "MP3", tr("เพลงเสียง") },
    };
    QStringList parts;
    const QLocale loc(QLocale::English);
    for (const auto &o : order)
        if (n.value(o.first) > 0)
            parts << QString("%1 %2").arg(o.second, loc.toString(n.value(o.first)));
    lbCountByType->setText(parts.join(QString::fromUtf8("   •   ")));
}

void SettingsDialog::on_btnUpdateSongs_clicked()
{
    if (!db->isNCNPath(ui->leNCNPath->text())) {
        QString title = tr("ไม่สามารถปรับปรุงฐานข้อมูลได้");
        QString msg = tr("ไม่มีโฟลเดอร์ Cursor, Lyrics, หรือ Song อยู่ในที่เก็บเพลง NCN"
                         "\nโปรดเลือกตำแหน่งที่เก็บเพลงให้ถูกต้อง");
        QMessageBox::information(this, title, msg, QMessageBox::Ok);
        return;
    }

    settings->setValue("NCNPath", ui->leNCNPath->text());
    settings->setValue("HNKPath", ui->leHNKPath->text());
    saveSongFolders();
    for (QPushButton *b : folderButtons)
        b->setEnabled(false);

    ui->lbUpdateText->show();
    ui->lbUpdateValue->show();

    ui->btnUpdateSongs->setEnabled(false);
    ui->btnNCNPath->setEnabled(false);
    ui->btnHNKPath->setEnabled(false);
    ui->lbCountSongsText->setEnabled(false);
    ui->lbCountSongsValue->setEnabled(false);

    db->setUpdateType(UpdateType::UpdateAll);
    db->start();
}

void SettingsDialog::on_upDbUpdateFinished()
{ 
    ui->btnHNKPath->setEnabled(true);
    ui->btnNCNPath->setEnabled(true);
    ui->btnKARPath->setEnabled(true);
    ui->lbCountSongsText->setEnabled(true);
    ui->lbCountSongsValue->setEnabled(true);
    ui->lbUpdateText->hide();
    ui->lbUpdateValue->hide();
    ui->btnUpdateSongs->setEnabled(true);
    ui->lbCountSongsValue->setText(QString::number(db->count()) + " เพลง");
    for (QPushButton *b : folderButtons)
        b->setEnabled(true);
    showCountByType();
    updateSidebarBadge();
}

void SettingsDialog::on_btnMapChannel_clicked()
{
    mainWin->showMidiMapper();
}

void SettingsDialog::on_cbMidiOut_activated(int index)
{
    const int synthIndex = ui->cbMidiOut->count() - 1;
    const int port = (index == synthIndex) ? -1 : index;
    if (port == mainWin->midiPlayer()->midiOutPortNumber())
        return;     // same output re-selected: don't stop playback / reopen port

    mainWin->stop();
    // remembered by device name (port numbers shift); MainWindow::applyMidiRouting connects it
    mainWin->setMidiOutWant(port == -1 ? QString() : ui->cbMidiOut->itemText(port));
    mainWin->applyMidiRouting();

    // show what is really active (a busy/missing port plays on the SoundFont until it shows up)
    const int cur = mainWin->midiPlayer()->midiOutPortNumber();
    ui->cbMidiOut->setCurrentIndex(cur == -1 ? synthIndex : cur);
}

void SettingsDialog::on_cbMidiIn_activated(int index)
{
    if (index == mainWin->midiPlayer()->midiInPortNumber() + 1) {
        // same device re-selected: nothing to do (don't stop playback / reopen port)
        settings->setValue("MidiInName", index > 0 ? ui->cbMidiIn->itemText(index) : QString());
        return;
    }
    // Changing the port while notes/program changes are streaming leaves the synth
    // with lost instrument assignments (everything turns to piano), so stop first.
    mainWin->stop();
    mainWin->setMidiInWant(index > 0 ? ui->cbMidiIn->itemText(index) : QString());
    mainWin->applyMidiRouting();
    ui->cbMidiIn->setCurrentIndex(mainWin->midiPlayer()->midiInPortNumber() + 1);
}

void SettingsDialog::on_cbAudioOut_activated(int index)
{
    /*if (ui->cbAudioOut->currentText() == "Default") {
        BASS_SetDevice(-1);
        settings->setValue("AudioOut", -1);
        return;
    }*/
    MidiSynthesizer *synth = mainWin->midiPlayer()->midiSynthesizer();

    const int normalCount = MidiSynthesizer::audioDevices().count() - 1;

    if (index >= normalCount)
    {
        // ASIO driver selected
        const int asio = index - normalCount;
        if (synth->asioDevice() == asio)
            return;

        mainWin->stop();
        if (!synth->setAsioDevice(asio))
        {
            QString why = synth->asioError();
            QMessageBox::warning(this, tr("ASIO"),
                                 tr("Could not start this ASIO driver. The normal output device is used instead.")
                                 + (why.isEmpty() ? QString() : "\n" + why));
            // synth fell back to the normal device: show it in the list
            int sel = synth->defaultDevice() - 1;
            if (sel < 0 || sel >= normalCount) sel = 0;
            ui->cbAudioOut->setCurrentIndex(sel);
        }
        settings->setValue("AsioDevice", synth->asioDevice());
        return;
    }

    if (synth->asioDevice() < 0 && index+1 == synth->defaultDevice())
        return;     // same device re-selected: don't rebuild the synth

    // Stop playback first so changing the output device mid-play can't garble the sound.
    mainWin->stop();
    synth->setAsioDevice(-1);
    settings->setValue("AsioDevice", -1);
    synth->setDefaultDevice(index+1);
    settings->setValue("SynthDefaultDevice", index+1);
    /*if (BASS_SetDevice(index) == BASS_OK) {
        settings->setValue("defaultAudioDevice", index);
    } else {
        QString title = "ไม่สามรถใช้อุปกรณ์เสียงที่เลือกได้";
        QString msg = "โปรดเลือกอุปกรณ์เสียงขาออกตัวอื่น หรือลองใหม่ในภายหลัง";
        QMessageBox::information(this, title, msg, QMessageBox::Ok);
        BASS_SetDevice(-1);
        ui->cbAudioOut->setCurrentIndex( BASS_GetDevice() );
    }*/
}

void SettingsDialog::onChbLockDrumToggled(bool checked)
{
    if (checked) {
        ui->cbLockDrum->setEnabled(true);
        mainWin->midiPlayer()->setLockDrum(true, ui->cbLockDrum->currentIndex());
    }
    else {
        ui->cbLockDrum->setEnabled(false);
        mainWin->midiPlayer()->setLockDrum(false);
    }

    settings->setValue("MidiLockDrum", checked);
}

void SettingsDialog::onChbLockSnareToggled(bool checked)
{
    if (checked) {
        ui->cbLockSnare->setEnabled(true);
        const QList<int> sn = MidiHelper::snareNumbers();
        const int si = ui->cbLockSnare->currentIndex();
        mainWin->midiPlayer()->setLockSnare(true, (si >= 0 && si < sn.count()) ? sn[si] : 38);
    }
    else {
        ui->cbLockSnare->setEnabled(false);
        mainWin->midiPlayer()->setLockSnare(false);
    }

    settings->setValue("MidiLockSnare", checked);
}

void SettingsDialog::onChbLockKickToggled(bool checked)
{
    if (checked) {
        ui->cbLockKick->setEnabled(true);
        mainWin->midiPlayer()->setLockKick(true, ui->cbLockKick->currentIndex() == 0 ? 35 : 36);
    }
    else {
        ui->cbLockKick->setEnabled(false);
        mainWin->midiPlayer()->setLockKick(false);
    }

    settings->setValue("MidiLockKick", checked);
}

void SettingsDialog::onChbLockBassToggled(bool checked)
{
    if (checked) {
        ui->cbLockBass->setEnabled(true);
        mainWin->midiPlayer()->setLockBass(true, ui->cbLockBass->currentIndex() + 32);
    }
    else {
        ui->cbLockBass->setEnabled(false);
        mainWin->midiPlayer()->setLockBass(false);
    }

    settings->setValue("MidiLockBass", checked);
}

void SettingsDialog::on_cbLockDrum_activated(int index)
{
    mainWin->midiPlayer()->setLockDrum(true, index);
    settings->setValue("MidiLockDrumNumber", index);
}

void SettingsDialog::on_cbLockSnare_activated(int index)
{
    const QList<int> sn = MidiHelper::snareNumbers();
    const int n = (index >= 0 && index < sn.count()) ? sn[index] : 38;

    mainWin->midiPlayer()->setLockSnare(true, n);
    settings->setValue("MidiLockSnareNumber", n);
}

void SettingsDialog::on_cbLockKick_activated(int index)
{
    const int n = (index == 0) ? 35 : 36;
    mainWin->midiPlayer()->setLockKick(true, n);
    settings->setValue("MidiLockKickNumber", n);
}

void SettingsDialog::on_cbLockBass_activated(int index)
{
    mainWin->midiPlayer()->setLockBass(true, index + 32);
    settings->setValue("MidiLockBassNumber", index + 32);
}

void SettingsDialog::onChbFloatPointToggled(bool checked)
{
    if (mainWin->midiPlayer()->midiOutPortNumber() == -1)
        mainWin->stop();

    mainWin->midiPlayer()->midiSynthesizer()->setUsetFloattingPoint(checked);
    settings->setValue("SynthFloatPoint", checked);
}

void SettingsDialog::onChbUseFXToggled(bool checked)
{
    mainWin->midiPlayer()->midiSynthesizer()->setUseFXRC(checked);
    settings->setValue("SynthUseFXRC", checked);
}

void SettingsDialog::onSliderBufferValueChanged(int value)
{
    MidiSynthesizer *synth = mainWin->midiPlayer()->midiSynthesizer();

    if (!mainWin->midiPlayer()->isPlayerStopped())
        mainWin->stop();

    if (synth->isOpened()) {
        synth->close();
        BASS_SetConfig(BASS_CONFIG_BUFFER, value);
        synth->open();
    } else {
        BASS_SetConfig(BASS_CONFIG_BUFFER, value);
    }

    settings->setValue("SynthBuffer", value);
}

void SettingsDialog::on_btnFont_clicked()
{
    bool ok;
    QFont f = QFontDialog::getFont(&ok, mainWin->lyricsWidget()->textFont(),
                                   this, "Select Font", QFontDialog::DontUseNativeDialog);
    if (ok) {
        settings->setValue("LyricsFamily", f.family());
        settings->setValue("LyricsSize", f.pointSize());
        settings->setValue("LyricsWeight", f.weight());
        settings->setValue("LyricsItalic", f.italic());
        settings->setValue("LyricsUnderline", f.underline());
        settings->setValue("LyricsStrikeOut", f.strikeOut());

        setLabelFontInfo(&f);

        mainWin->lyricsWidget()->setTextFont(f);
        if (mainWin->secondLyrics() != nullptr)
            mainWin->secondLyrics()->setTextFont(f);
    }
}

void SettingsDialog::onSpinLine1YValueChanged(int v)
{
    settings->setValue("LyricsLine1Y", v);
    mainWin->lyricsWidget()->setLine1Y(v);
    if (mainWin->secondLyrics() != nullptr)
        mainWin->secondLyrics()->setLine1Y(v);
}

void SettingsDialog::onSpinLine2YValueChanged(int v)
{
    settings->setValue("LyricsLine2Y", v);
    mainWin->lyricsWidget()->setLine2Y(v);
    if (mainWin->secondLyrics() != nullptr)
        mainWin->secondLyrics()->setLine2Y(v);
}

void SettingsDialog::onSpinAnmtTimeValueChanged(int v)
{
    settings->setValue("LyricsAnimationTime", v);
    mainWin->lyricsWidget()->setAnimationTime(v);
    if (mainWin->secondLyrics() != nullptr)
        mainWin->secondLyrics()->setAnimationTime(v);
}

void SettingsDialog::onChbLyrAutoSizeToggled(bool checked)
{
    settings->setValue("LyricsAutoFontSize", checked);
    mainWin->lyricsWidget()->setAutoFontSize(checked);
    if (mainWin->secondLyrics() != nullptr)
        mainWin->secondLyrics()->setAutoFontSize(checked);
}

void SettingsDialog::on_cbLine1X_activated(int index)
{
    settings->setValue("LyricsLine1X", index);
    LinePosition p = static_cast<LinePosition>(index);
    mainWin->lyricsWidget()->setLine1Position(p);
    if (mainWin->secondLyrics() != nullptr)
        mainWin->secondLyrics()->setLine1Position(p);
}

void SettingsDialog::on_cbLine2X_activated(int index)
{
    settings->setValue("LyricsLine2X", index);
    LinePosition p = static_cast<LinePosition>(index);
    mainWin->lyricsWidget()->setLine2Position(p);
    if (mainWin->secondLyrics() != nullptr)
        mainWin->secondLyrics()->setLine2Position(p);
}

void SettingsDialog::on_btnTextColor_clicked()
{
    QColor lC = mainWin->lyricsWidget()->textColor();
    QColor color = QColorDialog::getColor(lC, this, "Select Color",
                                          QColorDialog::DontUseNativeDialog);

    if (color.isValid()) {
        QString cn = color.name();
        settings->setValue("LyricsTextColor", cn);
        ui->lbTextColor->setStyleSheet("background-color : " + cn);
        ui->lbTextColor->setText(cn);

        mainWin->lyricsWidget()->setTextColor(color);
        if (mainWin->secondLyrics() != nullptr)
            mainWin->secondLyrics()->setTextColor(color);
    }
}

void SettingsDialog::on_btnTextBorderColor_clicked()
{
    QColor lC = mainWin->lyricsWidget()->textBorderColor();
    QColor color = QColorDialog::getColor(lC, this, "Select Color",
                                          QColorDialog::DontUseNativeDialog);

    if (color.isValid()) {
        QString cn = color.name();
        settings->setValue("LyricsTextBorderColor", cn);
        ui->lbTextBorderColor->setStyleSheet("background-color : " + cn);
        ui->lbTextBorderColor->setText(cn);

        mainWin->lyricsWidget()->setTextBorderColor(color);
        if (mainWin->secondLyrics() != nullptr)
            mainWin->secondLyrics()->setTextBorderColor(color);
    }
}

void SettingsDialog::on_btnTextBorderOutColor_clicked()
{
    QColor lC = mainWin->lyricsWidget()->textBorderOutColor();
    QColor color = QColorDialog::getColor(lC, this, "Select Color",
                                          QColorDialog::DontUseNativeDialog);

    if (color.isValid()) {
        QString cn = color.name();
        settings->setValue("LyricsTextBorderOutColor", cn);
        ui->lbTextBorderOutColor->setStyleSheet("background-color : " + cn);
        ui->lbTextBorderOutColor->setText(cn);

        mainWin->lyricsWidget()->setTextBorderOutColor(color);
        if (mainWin->secondLyrics() != nullptr)
            mainWin->secondLyrics()->setTextBorderOutColor(color);
    }
}

void SettingsDialog::onSpinTextBorderWidthValueChanged(int arg1)
{
    settings->setValue("LyricsTextBorderWidth", arg1);
    mainWin->lyricsWidget()->setTextBorderWidth(arg1);
    if (mainWin->secondLyrics() != nullptr)
        mainWin->secondLyrics()->setTextBorderWidth(arg1);
}

void SettingsDialog::onSpinTextBorderOutWidthValueChanged(int arg1)
{
    settings->setValue("LyricsTextBorderOutWidth", arg1);
    mainWin->lyricsWidget()->setTextBorderOutWidth(arg1);
    if (mainWin->secondLyrics() != nullptr)
        mainWin->secondLyrics()->setTextBorderOutWidth(arg1);
}

void SettingsDialog::on_btnCurColor_clicked()
{
    QColor lC = mainWin->lyricsWidget()->curColor();
    QColor color = QColorDialog::getColor(lC, this, "Select Color",
                                          QColorDialog::DontUseNativeDialog);

    if (color.isValid()) {
        QString cn = color.name();
        settings->setValue("LyricsCurColor", cn);
        ui->lbCurColor->setStyleSheet("background-color : " + cn);
        ui->lbCurColor->setText(cn);

        mainWin->lyricsWidget()->setCurColor(color);
        if (mainWin->secondLyrics() != nullptr)
            mainWin->secondLyrics()->setCurColor(color);
    }
}

void SettingsDialog::on_btnCurBorderColor_clicked()
{
    QColor lC = mainWin->lyricsWidget()->curBorderColor();
    QColor color = QColorDialog::getColor(lC, this, "Select Color",
                                          QColorDialog::DontUseNativeDialog);

    if (color.isValid()) {
        QString cn = color.name();
        settings->setValue("LyricsCurBorderColor", cn);
        ui->lbCurBorderColor->setStyleSheet("background-color : " + cn);
        ui->lbCurBorderColor->setText(cn);

        mainWin->lyricsWidget()->setCurBorderColor(color);
        if (mainWin->secondLyrics() != nullptr)
            mainWin->secondLyrics()->setCurBorderColor(color);
    }
}

void SettingsDialog::on_btnCurBorderOutColor_clicked()
{
    QColor lC = mainWin->lyricsWidget()->curBorderOutColor();
    QColor color = QColorDialog::getColor(lC, this, "Select Color",
                                          QColorDialog::DontUseNativeDialog);

    if (color.isValid()) {
        QString cn = color.name();
        settings->setValue("LyricsCurBorderOutColor", cn);
        ui->lbCurBorderOutColor->setStyleSheet("background-color : " + cn);
        ui->lbCurBorderOutColor->setText(cn);

        mainWin->lyricsWidget()->setCurBorderOutColor(color);
        if (mainWin->secondLyrics() != nullptr)
            mainWin->secondLyrics()->setCurBorderOutColor(color);
    }
}

void SettingsDialog::onSpinCurBorderWidthValueChanged(int arg1)
{
    settings->setValue("LyricsCurBorderWidth", arg1);
    mainWin->lyricsWidget()->setCurBorderWidth(arg1);
    if (mainWin->secondLyrics() != nullptr)
        mainWin->secondLyrics()->setCurBorderWidth(arg1);
}

void SettingsDialog::onSpinCurBorderOutWidthValueChanged(int arg1)
{
    settings->setValue("LyricsCurBorderOutWidth", arg1);
    mainWin->lyricsWidget()->setCurBorderOutWidth(arg1);
    if (mainWin->secondLyrics() != nullptr)
        mainWin->secondLyrics()->setCurBorderOutWidth(arg1);
}

void SettingsDialog::on_btnSfAdd_clicked()
{
    QStringList sfFiles = QFileDialog::getOpenFileNames(this,
                                                        tr("Add Soundfont"),
                                                        Utils::LAST_OPEN_DIR,
                                                        "SoundFont (*.sf2 *.SF2 *.kmsf *.KMSF *.sfz *.SFZ)");

    if (sfFiles.count() > 0)
        Utils::LAST_OPEN_DIR = QFileInfo(sfFiles[0]).dir().absolutePath();

    MidiSynthesizer *synth = mainWin->midiPlayer()->midiSynthesizer();
    for (const QString &sf : sfFiles)
    {
        if (synth->addSoundfont(sf))
            ui->listsfFiles->addItem(sf);
        else
        {
            QString title = tr("ไฟล์ซาวด์ฟ้อนท์ไม่ถูกต้อง");
            QString msg = tr("ไม่สามารถอ่านไฟล์ ") + sf + tr(" ได้\nโปรดลองเลือกไฟล์อื่น");
            QMessageBox::warning(this, title, msg, QMessageBox::Ok);
        }
    }
    settings->setValue("SynthSoundfonts", QVariant::fromValue(synth->soundfontFiles()));

    for (int i = 0; i < SF_PRESET_COUNT; i++) {
        QString sfKey = "SynthSoundfontsMap";
        QString drKey = "SynthSoundfontsDrumMap";
        if (i > 0) {
            sfKey = sfKey + QString::number(i);
            drKey = drKey + QString::number(i);
        }
        settings->setValue(sfKey, QVariant::fromValue(synth->getMapSoundfontIndex(i)));
        settings->setValue(drKey, QVariant::fromValue(synth->getDrumMapSfIndex(i)));
    }
}

void SettingsDialog::on_btnSfRemove_clicked()
{
    int i = ui->listsfFiles->currentRow();
    if (i < 0)
        return;

    delete ui->listsfFiles->takeItem(i);

    MidiSynthesizer *synth = mainWin->midiPlayer()->midiSynthesizer();
    synth->removeSoundfont(i);

    settings->setValue("SynthSoundfonts", QVariant::fromValue(synth->soundfontFiles()));

    for (int i = 0; i < SF_PRESET_COUNT; i++) {
        QString sfKey = "SynthSoundfontsMap";
        QString drKey = "SynthSoundfontsDrumMap";
        if (i > 0) {
            sfKey = sfKey + QString::number(i);
            drKey = drKey + QString::number(i);
        }
        settings->setValue(sfKey, QVariant::fromValue(synth->getMapSoundfontIndex(i)));
        settings->setValue(drKey, QVariant::fromValue(synth->getDrumMapSfIndex(i)));
    }
}

void SettingsDialog::on_btnSfUp_clicked()
{
    int i = ui->listsfFiles->currentRow();
    if (i <= 0)
        return;

    QListWidgetItem *item = ui->listsfFiles->takeItem(i);
    ui->listsfFiles->insertItem(i-1, item);
    ui->listsfFiles->setCurrentRow(i-1);

    MidiSynthesizer *synth = mainWin->midiPlayer()->midiSynthesizer();
    synth->swapSoundfont(i, i-1);

    settings->setValue("SynthSoundfonts", QVariant::fromValue(synth->soundfontFiles()));

    for (int i = 0; i < SF_PRESET_COUNT; i++) {
        QString sfKey = "SynthSoundfontsMap";
        QString drKey = "SynthSoundfontsDrumMap";
        if (i > 0) {
            sfKey = sfKey + QString::number(i);
            drKey = drKey + QString::number(i);
        }
        settings->setValue(sfKey, QVariant::fromValue(synth->getMapSoundfontIndex(i)));
        settings->setValue(drKey, QVariant::fromValue(synth->getDrumMapSfIndex(i)));
    }
}

void SettingsDialog::on_btnSfDown_clicked()
{
    int i = ui->listsfFiles->currentRow();
    if (i == (ui->listsfFiles->count() - 1) )
        return;

    QListWidgetItem *item = ui->listsfFiles->takeItem(i);
    ui->listsfFiles->insertItem(i+1, item);
    ui->listsfFiles->setCurrentRow(i+1);

    MidiSynthesizer *synth = mainWin->midiPlayer()->midiSynthesizer();
    synth->swapSoundfont(i, i+1);

    settings->setValue("SynthSoundfonts", QVariant::fromValue(synth->soundfontFiles()));

    for (int i = 0; i < SF_PRESET_COUNT; i++) {
        QString sfKey = "SynthSoundfontsMap";
        QString drKey = "SynthSoundfontsDrumMap";
        if (i > 0) {
            sfKey = sfKey + QString::number(i);
            drKey = drKey + QString::number(i);
        }
        settings->setValue(sfKey, QVariant::fromValue(synth->getMapSoundfontIndex(i)));
        settings->setValue(drKey, QVariant::fromValue(synth->getDrumMapSfIndex(i)));
    }
}

void SettingsDialog::onSliderSfValueChanged(int value)
{
    int i = ui->listsfFiles->currentRow();
    if (i == -1)
        return;

    MidiSynthesizer *synth = mainWin->midiPlayer()->midiSynthesizer();
    synth->setSoundfontVolume(i, value / 100.0f);
    ui->lbSfVolume->setText(QString::number(value));
}

void SettingsDialog::onListSfCurrentRowChanged(int currentRow)
{
    if (currentRow == -1)
        return;

    disconnect(ui->sliderSfVolume, SIGNAL(valueChanged(int)),
               this, SLOT(onSliderSfValueChanged(int)));

    MidiSynthesizer *synth = mainWin->midiPlayer()->midiSynthesizer();
    int v = synth->soundfontVolume(currentRow) * 100;
    ui->sliderSfVolume->setValue(v);
    ui->lbSfVolume->setText(QString::number(v));

    connect(ui->sliderSfVolume, SIGNAL(valueChanged(int)),
            this, SLOT(onSliderSfValueChanged(int)));
}

void SettingsDialog::onChbSfLoadAllToggled(bool value)
{
    mainWin->midiPlayer()->midiSynthesizer()->setLoadAllSoundfont(PerfMode::loadAllSoundfonts(value));
    settings->setValue("SynthSoundfontsLoadAll", value);
}

void SettingsDialog::on_btnSfMap_clicked()
{
    MidiSynthesizer *synth = mainWin->midiPlayer()->midiSynthesizer();
    MultiSoundfontDialog dlg(parentWidget(), synth);
    dlg.exec();
    // the files may have been added / removed / imported there
    ui->listsfFiles->clear();
    ui->listsfFiles->addItems(synth->soundfontFiles());
}

void SettingsDialog::on_btnEq_clicked()
{
    if (Equalizer31BandDialog::isOpenned())
        return;

    MidiSynthesizer *synth = mainWin->midiPlayer()->midiSynthesizer();

    Equalizer31BandDialog eqdlg(parentWidget(), synth->equalizer31BandFXs());
    eqdlg.setModal(true);
    eqdlg.adjustSize();
    eqdlg.setFixedSize(eqdlg.size());
    eqdlg.exec();

    if (synth->equalizer31BandFXs()[0]->isOn())
        ui->btnEq->setIcon(QIcon(":/Icons/circle_green.png"));
    else
        ui->btnEq->setIcon(QIcon(":/Icons/circle_red.png"));
}

void SettingsDialog::on_btnChorus_clicked()
{
    if (Chorus2Dialog::isOpenned())
        return;

    MidiSynthesizer *synth = mainWin->midiPlayer()->midiSynthesizer();

    Chorus2Dialog crDlg(parentWidget(), synth->chorusFXs());
    crDlg.setModal(true);
    crDlg.adjustSize();
    crDlg.setFixedSize(crDlg.size());
    crDlg.exec();

    if (synth->chorusFXs()[0]->isOn())
        ui->btnChorus->setIcon(QIcon(":/Icons/circle_green.png"));
    else
        ui->btnChorus->setIcon(QIcon(":/Icons/circle_red.png"));
}

void SettingsDialog::on_btnReverb_clicked()
{
    if (Reverb2Dialog::isOpenned())
        return;

    MidiSynthesizer *synth = mainWin->midiPlayer()->midiSynthesizer();

    Reverb2Dialog rvDlg(parentWidget(), synth->reverbFXs());
    rvDlg.setModal(true);
    rvDlg.adjustSize();
    rvDlg.setFixedSize(rvDlg.size());
    rvDlg.exec();

    if (synth->reverbFXs()[0]->isOn())
        ui->btnReverb->setIcon(QIcon(":/Icons/circle_green.png"));
    else
        ui->btnReverb->setIcon(QIcon(":/Icons/circle_red.png"));
}

void SettingsDialog::on_btnClose_clicked()
{
    close();
}

void SettingsDialog::updateSidebarBadge()
{
    if (!sidebarList)
        return;
    for (int i = 0; i < sidebarList->count(); ++i) {
        QListWidgetItem *it = sidebarList->item(i);
        if (it->data(Qt::UserRole).toInt() == 2) { // ฐานข้อมูลเพลง
            const int count = db ? db->count() : 0;
            const QString countStr = QLocale(QLocale::English).toString(count);
            it->setText(QString::fromUtf8("คลังเพลง  (%1)").arg(countStr));
            break;
        }
    }
}

void SettingsDialog::wrapTabScroll(QWidget *tabPage)
{
    if (!tabPage || !tabPage->layout())
        return;
    QLayout *oldLay = tabPage->layout();
    if (oldLay->count() == 1 && qobject_cast<QScrollArea *>(oldLay->itemAt(0)->widget()))
        return;

    QWidget *inner = new QWidget(tabPage);
    inner->setObjectName(QStringLiteral("settingsPageInner"));
    QVBoxLayout *nl = new QVBoxLayout(inner);
    int ml, mt, mr, mb;
    oldLay->getContentsMargins(&ml, &mt, &mr, &mb);
    nl->setContentsMargins(qMax(ml, 12), qMax(mt, 10), qMax(mr, 14), qMax(mb, 12));
    nl->setSpacing(qMax(oldLay->spacing(), 10));
    while (oldLay->count() > 0)
        nl->addItem(oldLay->takeAt(0));
    delete oldLay;

    std::function<void(QLayout *)> reparent = [&](QLayout *l) {
        for (int i = 0; i < l->count(); ++i) {
            QLayoutItem *it = l->itemAt(i);
            if (QWidget *w = it->widget()) {
                w->setParent(inner);
                w->show();
            } else if (QLayout *sub = it->layout()) {
                reparent(sub);
            }
        }
    };
    reparent(nl);

    QScrollArea *sa = new QScrollArea(tabPage);
    sa->setWidgetResizable(true);
    sa->setFrameShape(QFrame::NoFrame);
    sa->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    sa->viewport()->setObjectName(QStringLiteral("settingsViewport"));
    sa->viewport()->setAutoFillBackground(false);
    sa->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; border: none; }"));
    sa->setWidget(inner);
    inner->show();

    QVBoxLayout *tl = new QVBoxLayout(tabPage);
    tl->setContentsMargins(0, 0, 0, 0);
    tl->addWidget(sa);
}

void SettingsDialog::createShortcutsTab()
{
    QWidget *w = new QWidget();
    QVBoxLayout *vl = new QVBoxLayout(w);
    vl->setContentsMargins(0, 0, 0, 0);

    QScrollArea *sa = new QScrollArea(w);
    sa->setWidgetResizable(true);
    sa->setFrameShape(QFrame::NoFrame);
    sa->viewport()->setObjectName(QStringLiteral("settingsViewport"));
    sa->viewport()->setAutoFillBackground(false);
    sa->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; border: none; }"));

    QWidget *inner = new QWidget();
    inner->setObjectName(QStringLiteral("settingsPageInner"));
    QVBoxLayout *il = new QVBoxLayout(inner);
    il->setContentsMargins(14, 12, 18, 14);
    il->setSpacing(14);

    QLabel *head = new QLabel(
        QString::fromUtf8(
            "<div style='margin-bottom: 4px;'>"
            "<b style='font-size: 14pt; color: #f8fafc;'>ปุ่มลัดทั้งหมด (Keyboard Shortcuts)</b><br>"
            "<span style='font-size: 10.5pt; color: #94a3b8;'>ใช้ได้เมื่อไม่มีหน้าต่างอื่นเปิดอยู่ · "
            "คลิกขวาที่ไหนก็ได้เพื่อดูเมนู หรือกด <b>Ctrl + K</b> เพื่อเปิดหน้าต่างคำสั่งทั้งหมด</span>"
            "</div>"
        ), inner);
    head->setTextFormat(Qt::RichText);
    head->setWordWrap(true);
    il->addWidget(head);

    auto makeCard = [](const QString &title, const QString &htmlRows, QWidget *parent) {
        QGroupBox *box = new QGroupBox(title, parent);
        QVBoxLayout *bl = new QVBoxLayout(box);
        bl->setContentsMargins(14, 18, 14, 14);
        QLabel *lbl = new QLabel(box);
        lbl->setTextFormat(Qt::RichText);
        lbl->setWordWrap(true);
        lbl->setText(
            QString::fromUtf8(
                "<style>"
                ".key { background-color: #1e293b; color: #f8fafc; border: 1px solid #475569; "
                "       border-radius: 4px; padding: 3px 9px; font-weight: bold; }"
                "td { padding-top: 6px; padding-bottom: 6px; color: #f1f5f9; font-size: 11pt; }"
                "</style>"
                "<table cellpadding='4' cellspacing='0' style='width: 100%;'>%1</table>"
            ).arg(htmlRows)
        );
        bl->addWidget(lbl);
        return box;
    };

    // Verified against MainWindow.cpp (F1 help) & MainWindow_Keys.cpp
    const QString singRows = QString::fromUtf8(
        "<tr><td width='190'><span class='key'>F5</span>  <span class='key'>F6</span>  <span class='key'>F7</span></td><td><b>เล่น / พัก / หยุด</b></td></tr>"
        "<tr><td><span class='key'>F8</span>  <span class='key'>F9</span></td><td><b>เพลงก่อนหน้า / ข้ามไปเพลงถัดไป</b></td></tr>"
        "<tr><td><span class='key'>Home</span></td><td><b>เริ่มเพลงนี้ใหม่ตั้งแต่ต้น</b></td></tr>"
        "<tr><td><span class='key'>End</span></td><td><b>จบเพลง</b> แบบค่อย ๆ เบาลงแล้วไปเพลงถัดไป</td></tr>"
        "<tr><td><span class='key'>*</span></td><td><b>ตัด / คืนเสียงร้องนำ</b> (Vocal Cut / AI)</td></tr>"
        "<tr><td><span class='key'>Insert</span>  <span class='key'>Delete</span></td><td><b>ขึ้นคีย์ / ลงคีย์</b> (Transpose ทุกชนิดเพลง)</td></tr>"
        "<tr><td><span class='key'>Page Up</span>  <span class='key'>Page Down</span></td><td><b>เร็วขึ้น / ช้าลง</b> (เพลง MIDI · กด Shift = ทีละ 5)</td></tr>"
        "<tr><td><span class='key'>Ctrl</span> + <span class='key'>↑</span>  <span class='key'>↓</span></td><td><b>เพิ่ม / ลดเสียงหลัก</b></td></tr>"
        "<tr><td><span class='key'>Alt</span> + <span class='key'>↑</span>  <span class='key'>↓</span></td><td><b>ปรับความดังเฉพาะเพลงนี้</b> (จำไว้ครั้งหน้า)</td></tr>"
        "<tr><td><span class='key'>Ctrl</span> + <span class='key'>D</span>  /  <span class='key'>Pause</span></td><td><b>ค้างจังหวะกลอง</b> / ส่งเข้าเพลงต่อ (เพลง MIDI)</td></tr>"
        "<tr><td><span class='key'>F4</span>  /  <span class='key'>F11</span></td><td><b>เปิด-ปิด โหมดเมดเลย์</b> / ตั้งค่าเมดเลย์</td></tr>"
        "<tr><td><span class='key'>Alt</span> + <span class='key'>1..9</span></td><td><b>แป้นเสียงเชียร์</b> (Alt+0 ชุดถัดไป · Alt+Backspace หยุดหมด)</td></tr>"
        "<tr><td><span class='key'>F12</span></td><td><b>อัดเสียงร้อง</b> (ดนตรี + ไมค์ เป็นไฟล์ WAV)</td></tr>"
    );
    il->addWidget(makeCard(QString::fromUtf8("ระหว่างร้อง (ใช้บ่อยที่สุด)"), singRows, inner));

    const QString searchRows = QString::fromUtf8(
        "<tr><td width='190'><span class='key'>พิมพ์ชื่อเพลง</span></td><td><b>ค้นหาเพลง</b> จากชื่อ / ศิลปิน / เนื้อร้อง / รหัส</td></tr>"
        "<tr><td><span class='key'>↑</span>  <span class='key'>↓</span>  <span class='key'>Enter</span></td><td><b>เลือกเพลงในคิวหรือผลค้นหา</b> แล้วเล่น / ต่อคิว</td></tr>"
        "<tr><td><span class='key'>Space</span></td><td><b>แสดงรายละเอียดเพลงที่เล่นอยู่</b></td></tr>"
        "<tr><td><span class='key'>Delete</span></td><td><b>เอาออกจากคิว</b> (เมื่อเปิดรายการคิวเพลง)</td></tr>"
        "<tr><td><span class='key'>+</span>  <span class='key'>−</span></td><td><b>เลื่อนลำดับเพลงในคิว</b> ขึ้น / ลง</td></tr>"
        "<tr><td><span class='key'>Ctrl</span> + <span class='key'>←</span> <span class='key'>→</span> / <span class='key'>↑</span> <span class='key'>↓</span></td><td><b>ตั้งความเร็ว / คีย์</b> ของเพลงในคิวก่อนเล่น</td></tr>"
        "<tr><td><span class='key'>Ctrl</span> + <span class='key'>S</span> / <span class='key'>O</span></td><td><b>บันทึก / เปิด รายการคิวเพลง</b></td></tr>"
        "<tr><td><span class='key'>Ctrl</span> + <span class='key'>Delete</span></td><td><b>ลบเพลงออกจากคลังเพลง</b> (ถามยืนยันก่อน)</td></tr>"
    );
    il->addWidget(makeCard(QString::fromUtf8("ค้นหาเพลงและคิวเพลง"), searchRows, inner));

    const QString systemRows = QString::fromUtf8(
        "<tr><td width='190'><span class='key'>Ctrl</span> + <span class='key'>K</span></td><td><b>คำสั่งทั้งหมด (Command Palette)</b> ค้นหาทุกเมนู</td></tr>"
        "<tr><td><span class='key'>F10</span></td><td><b>ค้นหาเพลง YouTube</b> แล้วเล่นสดหรือเข้าคิว</td></tr>"
        "<tr><td><span class='key'>F2</span>  /  <span class='key'>F3</span></td><td><b>เพิ่มเพลงโปรด / เปิดรายการเพลงโปรดและประวัติ</b></td></tr>"
        "<tr><td><span class='key'>Ctrl</span> + <span class='key'>L</span></td><td><b>ล็อกหน้าจอสำหรับร้าน</b> (Shop Mode)</td></tr>"
        "<tr><td><span class='key'>ดับเบิลคลิกบนจอ</span></td><td><b>สลับเต็มจอ / หน้าต่างปกติ</b></td></tr>"
        "<tr><td><span class='key'>F1</span></td><td><b>เปิดคู่มือการใช้งาน</b></td></tr>"
    );
    il->addWidget(makeCard(QString::fromUtf8("คำสั่ง เมนู และหน้าจอ"), systemRows, inner));

    il->addStretch(1);
    sa->setWidget(inner);
    vl->addWidget(sa);

    ui->tabWidget->addTab(w, QString::fromUtf8("ปุ่มลัด"));
}

void SettingsDialog::createPortableTab()
{
    QWidget *w = new QWidget();
    QVBoxLayout *vl = new QVBoxLayout(w);
    vl->setContentsMargins(0, 0, 0, 0);

    QScrollArea *sa = new QScrollArea(w);
    sa->setWidgetResizable(true);
    sa->setFrameShape(QFrame::NoFrame);
    sa->viewport()->setObjectName(QStringLiteral("settingsViewport"));
    sa->viewport()->setAutoFillBackground(false);
    sa->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; border: none; }"));

    QWidget *inner = new QWidget();
    inner->setObjectName(QStringLiteral("settingsPageInner"));
    QVBoxLayout *il = new QVBoxLayout(inner);
    il->setContentsMargins(14, 12, 18, 14);
    il->setSpacing(14);

    QLabel *head = new QLabel(
        QString::fromUtf8(
            "<div style='margin-bottom: 4px;'>"
            "<b style='font-size: 14pt; color: #f8fafc;'>ไดรฟ์พกพาและไฟล์ข้อมูล</b><br>"
            "<span style='font-size: 10.5pt; color: #94a3b8;'>สร้าง Flash Drive พกพา และตรวจสอบที่อยู่ไฟล์ข้อมูลของโปรแกรม</span>"
            "</div>"
        ), inner);
    head->setTextFormat(Qt::RichText);
    head->setWordWrap(true);
    il->addWidget(head);

    QGroupBox *boxPort = new QGroupBox(QString::fromUtf8("สร้างไดรฟ์พกพา (Flash Drive / External HD)"), inner);
    QVBoxLayout *bpl = new QVBoxLayout(boxPort);
    bpl->setContentsMargins(14, 18, 14, 14);
    QLabel *portDesc = new QLabel(
        QString::fromUtf8("คัดลอกโปรแกรม การตั้งค่า คลังเพลง ซาวด์ฟอนต์ และ VST ลงแฟลชไดรฟ์ "
                          "นำไปเสียบเล่นกับคอมพิวเตอร์เครื่องอื่นได้ทันทีโดยไม่ต้องติดตั้งใหม่"), boxPort);
    portDesc->setWordWrap(true);
    portDesc->setStyleSheet(QStringLiteral("color: #cbd5e1; font-size: 11pt;"));
    QPushButton *btnOpenPort = new QPushButton(QString::fromUtf8("เปิดเครื่องมือสร้างไดรฟ์พกพา..."), boxPort);
    btnOpenPort->setIcon(MenuIcons::make(MenuIcons::Download));
    btnOpenPort->setMinimumHeight(40);
    btnOpenPort->setStyleSheet(QStringLiteral("background-color: #0284c7; color: white; font-weight: bold; font-size: 11pt;"));
    connect(btnOpenPort, &QPushButton::clicked, this, [this]() {
        mainWin->openPortableDrive();
    });
    bpl->addWidget(portDesc);
    bpl->addSpacing(8);
    bpl->addWidget(btnOpenPort);
    il->addWidget(boxPort);

    QGroupBox *boxFolders = new QGroupBox(QString::fromUtf8("ที่อยู่ไฟล์ข้อมูลของโปรแกรม"), inner);
    QGridLayout *fgl = new QGridLayout(boxFolders);
    fgl->setContentsMargins(14, 18, 14, 14);
    fgl->setSpacing(10);

    fgl->addWidget(new QLabel(QString::fromUtf8("โฟลเดอร์โปรแกรม:"), boxFolders), 0, 0);
    QLineEdit *leAppDir = new QLineEdit(QDir::toNativeSeparators(QApplication::applicationDirPath()), boxFolders);
    leAppDir->setReadOnly(true);
    fgl->addWidget(leAppDir, 0, 1);

    fgl->addWidget(new QLabel(QString::fromUtf8("ฐานข้อมูลเพลง:"), boxFolders), 1, 0);
    QLineEdit *leDbFile = new QLineEdit(QDir::toNativeSeparators(Config::DATABASE_FILE_PATH), boxFolders);
    leDbFile->setReadOnly(true);
    fgl->addWidget(leDbFile, 1, 1);

    fgl->addWidget(new QLabel(QString::fromUtf8("ไฟล์ตั้งค่าระบบ:"), boxFolders), 2, 0);
    QLineEdit *leCfgFile = new QLineEdit(QDir::toNativeSeparators(Config::CONFIG_APP_FILE_PATH), boxFolders);
    leCfgFile->setReadOnly(true);
    fgl->addWidget(leCfgFile, 2, 1);

    QPushButton *btnOpenFolder = new QPushButton(QString::fromUtf8("เปิดโฟลเดอร์โปรแกรมใน Windows Explorer"), boxFolders);
    btnOpenFolder->setIcon(MenuIcons::make(MenuIcons::Open));
    btnOpenFolder->setMinimumHeight(38);
    connect(btnOpenFolder, &QPushButton::clicked, this, []() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QApplication::applicationDirPath()));
    });
    fgl->addWidget(btnOpenFolder, 3, 0, 1, 2);
    il->addWidget(boxFolders);

    il->addStretch(1);
    sa->setWidget(inner);
    vl->addWidget(sa);

    ui->tabWidget->addTab(w, QString::fromUtf8("ไดรฟ์พกพา"));
}

void SettingsDialog::createBackgroundTab()
{
    QWidget *w = new QWidget();
    QVBoxLayout *vl = new QVBoxLayout(w);
    vl->setContentsMargins(14, 12, 18, 14);
    vl->setSpacing(12);

    QLabel *head = new QLabel(
        QString::fromUtf8(
            "<div style='margin-bottom: 4px;'>"
            "<b style='font-size: 14pt; color: #f8fafc;'>พื้นหลังหน้าจอ (Background)</b><br>"
            "<span style='font-size: 10.5pt; color: #94a3b8;'>เลือกแสดงเป็นสีพื้น รูปภาพ สไลด์ภาพหลายรูป หรือวิดีโอพื้นหลัง</span>"
            "</div>"
        ), w);
    head->setTextFormat(Qt::RichText);
    head->setWordWrap(true);
    vl->addWidget(head);

    if (ui->groupBox_9 && ui->verticalLayout_2) {
        ui->verticalLayout_2->removeWidget(ui->groupBox_9);
        ui->groupBox_9->setParent(w);
        vl->addWidget(ui->groupBox_9);
    }
    vl->addStretch(1);

    ui->tabWidget->addTab(w, QString::fromUtf8("พื้นหลัง"));
    wrapTabScroll(w);
}

static void applySettingsDarkPalette(QWidget *w)
{
    QPalette p;
    p.setColor(QPalette::Window, QColor("#0f172a"));
    p.setColor(QPalette::WindowText, QColor("#f1f5f9"));
    p.setColor(QPalette::Base, QColor("#070b14"));
    p.setColor(QPalette::AlternateBase, QColor("#131c2e"));
    p.setColor(QPalette::ToolTipBase, QColor("#1e293b"));
    p.setColor(QPalette::ToolTipText, QColor("#f8fafc"));
    p.setColor(QPalette::Text, QColor("#f8fafc"));
    p.setColor(QPalette::Button, QColor("#1e293b"));
    p.setColor(QPalette::ButtonText, QColor("#f8fafc"));
    p.setColor(QPalette::BrightText, QColor("#ffffff"));
    p.setColor(QPalette::Link, QColor("#38bdf8"));
    p.setColor(QPalette::Highlight, QColor("#0284c7"));
    p.setColor(QPalette::HighlightedText, QColor("#ffffff"));
    p.setColor(QPalette::Light, QColor("#334155"));
    p.setColor(QPalette::Midlight, QColor("#1e293b"));
    p.setColor(QPalette::Mid, QColor("#334155"));
    p.setColor(QPalette::Dark, QColor("#475569"));
    p.setColor(QPalette::Shadow, QColor("#020617"));
    p.setColor(QPalette::Disabled, QPalette::Text, QColor("#64748b"));
    p.setColor(QPalette::Disabled, QPalette::WindowText, QColor("#64748b"));
    p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor("#64748b"));
    w->setPalette(p);
}

static QString settingsWhiteArrowPath()
{
    const QString dir = QDir::tempPath() + QStringLiteral("/PTHKKaraokeTheme");
    QDir().mkpath(dir);
    const QString file = dir + QStringLiteral("/settings-combo-arrow-light.png");
    if (!QFile::exists(file)) {
        QPixmap pm(16, 16);
        pm.fill(Qt::transparent);
        QPainter g(&pm);
        g.setRenderHint(QPainter::Antialiasing, true);
        QPen pen(QColor("#cbd5e1"), 2.4);
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        g.setPen(pen);
        g.drawPolyline(QPolygonF() << QPointF(3.5, 6.0) << QPointF(8.0, 10.5) << QPointF(12.5, 6.0));
        pm.save(file, "PNG");
    }
    return file;
}

void SettingsDialog::setupModernSidebar()
{
    this->setObjectName(QStringLiteral("SettingsDialog"));
    this->setWindowTitle(QString::fromUtf8("ตั้งค่า - PTHK Karaoke"));
    this->setMinimumSize(900, 580);
    this->resize(960, 650);
    applySettingsDarkPalette(this);

    const QString arrowPng = settingsWhiteArrowPath();

    // Scoped exclusively to #SettingsDialog so child dialogs (MultiSoundfontDialog, EQ, etc.)
    // keep the user's app Theme cleanly without inheriting broken half-dark styles.
    QString qss = QStringLiteral(
        "#SettingsDialog, #SettingsDialog * { font-family: 'Leelawadee UI', 'Segoe UI', 'Tahoma', sans-serif; }"
        "#SettingsDialog {"
        "  background-color: #0b1120;"
        "  color: #f1f5f9;"
        "  font-size: 11pt;"
        "}"
        "#SettingsDialog QListWidget#settingsSidebar {"
        "  background-color: #070b14;"
        "  border: 1px solid #1e293b;"
        "  border-radius: 8px;"
        "  padding: 6px;"
        "  outline: none;"
        "  color: #cbd5e1;"
        "  font-size: 11pt;"
        "}"
        "#SettingsDialog QListWidget#settingsSidebar::item {"
        "  height: 44px;"
        "  padding-left: 10px;"
        "  padding-right: 10px;"
        "  border-radius: 6px;"
        "  margin-bottom: 3px;"
        "}"
        "#SettingsDialog QListWidget#settingsSidebar::item:hover {"
        "  background-color: #162032;"
        "  color: #ffffff;"
        "}"
        "#SettingsDialog QListWidget#settingsSidebar::item:selected {"
        "  background-color: #1e293b;"
        "  color: #38bdf8;"
        "  border-left: 4px solid #38bdf8;"
        "  font-weight: bold;"
        "}"
        "#SettingsDialog QLineEdit#sidebarSearch {"
        "  background-color: #070b14;"
        "  border: 1px solid #334155;"
        "  border-radius: 6px;"
        "  padding: 8px 12px;"
        "  color: #f8fafc;"
        "  font-size: 11pt;"
        "}"
        "#SettingsDialog QLineEdit#sidebarSearch:focus {"
        "  border: 1px solid #38bdf8;"
        "  background-color: #0f172a;"
        "}"
        "#SettingsDialog QTabWidget::pane {"
        "  border: 1px solid #1e293b;"
        "  background-color: #0f172a;"
        "  border-radius: 8px;"
        "  padding: 6px;"
        "}"
        "#SettingsDialog QTabWidget > QStackedWidget > QWidget,"
        "#SettingsDialog QScrollArea,"
        "#SettingsDialog #settingsViewport,"
        "#SettingsDialog #settingsPageInner {"
        "  background-color: #0f172a;"
        "  color: #f1f5f9;"
        "}"
        "#SettingsDialog QFrame[frameShape=\"6\"], #SettingsDialog QFrame[frameShape=\"1\"] {"
        "  background-color: #070b14;"
        "  border: 1px solid #1e293b;"
        "  border-radius: 6px;"
        "}"
        "#SettingsDialog QGroupBox {"
        "  background-color: #131c2e;"
        "  border: 1px solid #1e293b;"
        "  border-radius: 8px;"
        "  margin-top: 18px;"
        "  padding: 16px 12px 12px 12px;"
        "  font-weight: bold;"
        "  color: #38bdf8;"
        "  font-size: 11pt;"
        "}"
        "#SettingsDialog QGroupBox::title {"
        "  subcontrol-origin: margin;"
        "  subcontrol-position: top left;"
        "  left: 14px;"
        "  padding: 0 8px;"
        "  color: #38bdf8;"
        "}"
        "#SettingsDialog QLabel, #SettingsDialog QCheckBox, #SettingsDialog QRadioButton {"
        "  color: #f1f5f9;"
        "  background-color: transparent;"
        "  font-size: 11pt;"
        "}"
        "#SettingsDialog QLabel:disabled, #SettingsDialog QCheckBox:disabled, #SettingsDialog QRadioButton:disabled {"
        "  color: #64748b;"
        "}"
        "#SettingsDialog QCheckBox, #SettingsDialog QRadioButton { spacing: 8px; padding: 2px 0; }"
        "#SettingsDialog QCheckBox::indicator {"
        "  width: 17px; height: 17px; border: 1px solid #475569; border-radius: 4px; background-color: #070b14;"
        "}"
        "#SettingsDialog QCheckBox::indicator:hover { border-color: #38bdf8; }"
        "#SettingsDialog QCheckBox::indicator:checked {"
        "  background-color: #0284c7; border-color: #38bdf8; image: url(:/Icons/check_white.png);"
        "}"
        "#SettingsDialog QRadioButton::indicator {"
        "  width: 15px; height: 15px; border: 1px solid #475569; border-radius: 8px; background-color: #070b14;"
        "}"
        "#SettingsDialog QRadioButton::indicator:hover { border-color: #38bdf8; }"
        "#SettingsDialog QRadioButton::indicator:checked {"
        "  border-color: #38bdf8;"
        "  background-color: qradialgradient(cx:0.5, cy:0.5, radius:0.5, fx:0.5, fy:0.5,"
        "    stop:0 #ffffff, stop:0.4 #ffffff, stop:0.5 #0284c7, stop:1 #0284c7);"
        "}"
        "#SettingsDialog QLineEdit, #SettingsDialog QSpinBox, #SettingsDialog QDoubleSpinBox, #SettingsDialog QComboBox {"
        "  background-color: #070b14;"
        "  border: 1px solid #334155;"
        "  border-radius: 6px;"
        "  padding: 5px 10px;"
        "  color: #f8fafc;"
        "  font-size: 11pt;"
        "  min-height: 24px;"
        "}"
        "#SettingsDialog QLineEdit:focus, #SettingsDialog QSpinBox:focus, #SettingsDialog QDoubleSpinBox:focus, #SettingsDialog QComboBox:focus {"
        "  border: 1px solid #38bdf8;"
        "  background-color: #0f172a;"
        "}"
        "#SettingsDialog QComboBox::drop-down {"
        "  subcontrol-origin: padding; subcontrol-position: center right; width: 26px;"
        "  border: none; border-left: 1px solid #334155; background: transparent;"
        "}"
        "#SettingsDialog QComboBox::down-arrow { image: url(\"@ARROW\"); width: 14px; height: 14px; }"
        "#SettingsDialog QComboBox QAbstractItemView {"
        "  background-color: #070b14;"
        "  color: #f8fafc;"
        "  border: 1px solid #334155;"
        "  selection-background-color: #0284c7;"
        "  selection-color: #ffffff;"
        "  outline: none;"
        "}"
        "#SettingsDialog QPushButton {"
        "  background-color: #1e293b;"
        "  border: 1px solid #334155;"
        "  border-radius: 6px;"
        "  color: #f8fafc;"
        "  padding: 6px 14px;"
        "  font-size: 10.5pt;"
        "  font-weight: bold;"
        "  min-height: 26px;"
        "}"
        "#SettingsDialog QPushButton:hover { background-color: #334155; border-color: #475569; }"
        "#SettingsDialog QPushButton:pressed { background-color: #0f172a; }"
        "#SettingsDialog QPushButton:disabled { color: #64748b; background-color: #0f172a; border-color: #1e293b; }"
        "#SettingsDialog QListWidget, #SettingsDialog QTreeView, #SettingsDialog QTableView {"
        "  background-color: #070b14;"
        "  border: 1px solid #1e293b;"
        "  border-radius: 6px;"
        "  color: #f1f5f9;"
        "  font-size: 10.5pt;"
        "}"
        "#SettingsDialog QProgressBar {"
        "  background-color: #070b14;"
        "  border: 1px solid #1e293b;"
        "  border-radius: 6px;"
        "  text-align: center;"
        "  color: #ffffff;"
        "  font-weight: bold;"
        "}"
        "#SettingsDialog QProgressBar::chunk { background-color: #0284c7; border-radius: 5px; }"
        "#SettingsDialog QScrollBar:vertical { background: #070b14; width: 8px; border-radius: 4px; }"
        "#SettingsDialog QScrollBar::handle:vertical { background: #334155; min-height: 24px; border-radius: 4px; }"
        "#SettingsDialog QScrollBar::handle:vertical:hover { background: #475569; }"
        "#SettingsDialog QScrollBar:horizontal { background: #070b14; height: 8px; border-radius: 4px; }"
        "#SettingsDialog QScrollBar::handle:horizontal { background: #334155; min-width: 24px; border-radius: 4px; }"
    );
    qss.replace(QStringLiteral("@ARROW"), arrowPng);
    this->setStyleSheet(qss);

    // Hide old tab bar and make all dense tabs scrollable so nothing clips at 11pt
    ui->tabWidget->tabBar()->hide();
    ui->tabWidget->setDocumentMode(true);
    wrapTabScroll(ui->tab);
    wrapTabScroll(ui->tab_2);
    wrapTabScroll(ui->tab_3);
    wrapTabScroll(ui->tab_5);

    // Left Sidebar
    QWidget *sidebarWidget = new QWidget(this);
    sidebarWidget->setFixedWidth(250);
    QVBoxLayout *sideLay = new QVBoxLayout(sidebarWidget);
    sideLay->setContentsMargins(0, 0, 8, 0);
    sideLay->setSpacing(8);

    sidebarSearch = new QLineEdit(sidebarWidget);
    sidebarSearch->setObjectName(QStringLiteral("sidebarSearch"));
    sidebarSearch->setPlaceholderText(QString::fromUtf8("ค้นหาการตั้งค่า..."));
    sidebarSearch->setClearButtonEnabled(true);
    sideLay->addWidget(sidebarSearch);

    sidebarList = new QListWidget(sidebarWidget);
    sidebarList->setObjectName(QStringLiteral("settingsSidebar"));
    sidebarList->setFocusPolicy(Qt::NoFocus);
    sidebarList->setIconSize(QSize(20, 20));
    sideLay->addWidget(sidebarList, 1);

    QLabel *verLabel = new QLabel(QString::fromUtf8("PTHK Karaoke  v%1").arg(QString::fromUtf8(VER_FILEVERSION_STR)), sidebarWidget);
    verLabel->setStyleSheet(QStringLiteral("color: #64748b; font-size: 9.5pt; padding-left: 6px;"));
    sideLay->addWidget(verLabel);

    struct NavItem { MenuIcons::Kind icon; QString text; int tabIndex; QString keywords; };
    const QList<NavItem> navItems = {
        { MenuIcons::Settings,  QString::fromUtf8("ตั้งค่าทั่วไป"),          0, QString::fromUtf8("ทั่วไป เล่น ลบ เวลา อัปเดต general play playlist update") },
        { MenuIcons::Open,      QString::fromUtf8("คลังเพลง"),                2, QString::fromUtf8("คลังเพลง ฐานข้อมูล เพลง ncn emk hnk kar sib video mp3 สแกน ซ้ำ songs database scan") },
        { MenuIcons::Speaker,   QString::fromUtf8("เสียงออกและอุปกรณ์"),     3, QString::fromUtf8("อุปกรณ์ เสียง asio driver output ลำโพง buffer latency device audio") },
        { MenuIcons::Soundfont, QString::fromUtf8("ซาวด์ฟอนต์"),              4, QString::fromUtf8("ซาวด์ฟอนต์ soundfont sf2 sf3 synth มิดี้ midi eq reverb chorus") },
        { MenuIcons::Book,      QString::fromUtf8("เนื้อร้อง"),               1, QString::fromUtf8("เนื้อร้อง เนื้อเพลง ฟอนต์ สี ตัวอักษร ปาด ขอบ lyrics font color") },
        { MenuIcons::Video,     QString::fromUtf8("พื้นหลัง"),                7, QString::fromUtf8("พื้นหลัง สี รูป สไลด์ วิดีโอ background image color slideshow video") },
        { MenuIcons::Help,      QString::fromUtf8("ปุ่มลัด"),                 5, QString::fromUtf8("ปุ่มลัด คีย์ลัด คีย์ ทางลัด shortcuts keys f5 end space alt ctrl") },
        { MenuIcons::Download,  QString::fromUtf8("ไดรฟ์พกพาและข้อมูล"),    6, QString::fromUtf8("ไดรฟ์พกพา แฟลชไดรฟ์ พกพา ข้อมูล portable flash usb data") }
    };

    for (const auto &item : navItems) {
        QListWidgetItem *it = new QListWidgetItem(MenuIcons::make(item.icon), item.text, sidebarList);
        it->setData(Qt::UserRole, item.tabIndex);
        it->setData(Qt::UserRole + 1, item.keywords);
    }

    connect(sidebarList, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row < 0 || row >= sidebarList->count())
            return;
        const int targetTab = sidebarList->item(row)->data(Qt::UserRole).toInt();
        if (targetTab >= 0 && targetTab < ui->tabWidget->count())
            ui->tabWidget->setCurrentIndex(targetTab);
    });

    connect(ui->tabWidget, &QTabWidget::currentChanged, this, [this](int tabIdx) {
        for (int i = 0; i < sidebarList->count(); ++i) {
            if (sidebarList->item(i)->data(Qt::UserRole).toInt() == tabIdx) {
                QSignalBlocker b(sidebarList);
                sidebarList->setCurrentRow(i);
                break;
            }
        }
    });

    connect(sidebarSearch, &QLineEdit::textChanged, this, [this](const QString &q) {
        const QString query = q.trimmed().toLower();
        int firstMatchRow = -1;
        for (int i = 0; i < sidebarList->count(); ++i) {
            QListWidgetItem *it = sidebarList->item(i);
            const QString text = it->text().toLower();
            const QString keywords = it->data(Qt::UserRole + 1).toString().toLower();
            const bool match = query.isEmpty() || text.contains(query) || keywords.contains(query);
            it->setHidden(!match);
            if (match && firstMatchRow == -1)
                firstMatchRow = i;
        }
        if (!query.isEmpty() && firstMatchRow >= 0)
            sidebarList->setCurrentRow(firstMatchRow);
    });

    // Clean footer button ("Esc  ปิด")
    ui->btnClose->setText(QString::fromUtf8("Esc  ปิด"));
    ui->btnClose->setShortcut(QKeySequence(Qt::Key_Escape));
    ui->btnClose->setMinimumHeight(36);
    if (ui->horizontalLayout_20) {
        QLabel *hint = new QLabel(QString::fromUtf8("เคล็ดลับ: กด Ctrl + K ที่หน้าจอหลักเพื่อเปิดหน้าต่าง \"คำสั่งทั้งหมด\""), this);
        hint->setStyleSheet(QStringLiteral("color: #64748b; font-size: 9.5pt;"));
        ui->horizontalLayout_20->insertWidget(0, hint);
    }

    // Horizontal split layout: Sidebar | Content
    QHBoxLayout *bodyLay = new QHBoxLayout();
    bodyLay->setContentsMargins(0, 0, 0, 0);
    bodyLay->setSpacing(10);

    ui->verticalLayout_15->removeWidget(ui->tabWidget);
    bodyLay->addWidget(sidebarWidget, 0);
    bodyLay->addWidget(ui->tabWidget, 1);

    ui->verticalLayout_15->setContentsMargins(14, 12, 14, 12);
    ui->verticalLayout_15->setSpacing(10);
    ui->verticalLayout_15->insertLayout(0, bodyLay);

    sidebarList->setCurrentRow(0);
    updateSidebarBadge();
}
