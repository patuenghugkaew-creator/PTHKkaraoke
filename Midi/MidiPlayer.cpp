#include "Config.h"
#include "MidiPlayer.h"
#include <cmath>
#include <QCoreApplication>
#include <QSettings>
#include "Midi/FaderTaper.h"
#include <algorithm>

#include <QtMath>

#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#endif


MidiPlayer::MidiPlayer(QObject *parent) : QObject(parent)
{
    _midiSeq = new MidiSequencer();

    _midiSynth  = new MidiSynthesizer();

    loadMedleySettings();

    // start on the SoundFont synthesizer (MainWindow then applies the saved routing). The old code opened
    // the first MIDI device here for nothing, which could hold a port another program needs.
    setMidiOut(-1);
}

MidiPlayer::~MidiPlayer()
{
    delete _midiSeq;

    if (_midiSeqTemp != nullptr)
        delete _midiSeqTemp;

    {
        QMutexLocker lk(&_outsMx);
        for (MidiOut *out : _midiOuts.values()) {
            if (out) {
                out->closePort();
                delete out;
            }
        }
        _midiOuts.clear();
    }

    delete _midiSynth;
}

QStringList MidiPlayer::midiDevices()
{
    QStringList outName;

    #ifdef _WIN32
    UINT outCount = midiOutGetNumDevs();
    for (UINT i=0; i<outCount; i++)
    {
        MIDIOUTCAPS outCaps;
        if (midiOutGetDevCaps(i, &outCaps, sizeof(MIDIOUTCAPS))  != MMSYSERR_NOERROR) {
            outName.append(QString("(MIDI %1)").arg(i));      // keep the index = the device number
            continue;
        }
        outName.append(QString::fromStdWString(outCaps.szPname));
    }
    #else
    MidiOut o;
    for (int i=0; i<o.getPortCount(); i++) {
        outName.append(QString::fromStdString(o.getPortName(i)));
    }
    #endif

    return outName;
}

QStringList MidiPlayer::midiInDevices()
{
    QStringList inName;

    #ifdef _WIN32
    UINT inCount = midiInGetNumDevs();
    for (UINT i=0; i<inCount; i++)
    {
        MIDIINCAPS inCaps;
        if (midiInGetDevCaps(i, &inCaps, sizeof(MIDIINCAPS))  != MMSYSERR_NOERROR) {
            inName.append(QString("(MIDI %1)").arg(i));       // keep the index = the device number
            continue;
        }
        inName.append(QString::fromStdWString(inCaps.szPname));
    }
    #else
    RtMidiIn in;
    for (int i=0; i<in.getPortCount(); i++) {
        inName.append(QString::fromStdString(in.getPortName(i)));
    }
    #endif

    return inName;
}

bool MidiPlayer::isSnareNumber(int num)
{
    if ( (num == 31) || (num == 34) || (num == 38) || (num == 40) )
        return true;
    else
        return false;
}

bool MidiPlayer::isKickNumber(int num)
{
    return (num == 35) || (num == 36);
}

bool MidiPlayer::isBassInstrument(int ints)
{
    if ( (ints < 32) || (ints > 39) )
        return false;
    else
        return true;
}

MidiFile *MidiPlayer::midiFile()
{
    return _midiSeq->midiFile();
}

MidiFile *MidiPlayer::midiFileTemp()
{
    if (_midiSeqTemp == nullptr)
        return nullptr;
    else
        return _midiSeqTemp->midiFile();
}

bool MidiPlayer::isUsedMidiSynthesizer()
{
    for (int i=0; i<16; i++)
    {
        if (_midiChannels[i].port() == -1)
            return true;
    }

    return false;
}

bool MidiPlayer::isPlayerPlaying()
{
    return _midiSeq->isSeqPlaying();
}

bool MidiPlayer::isPlayerStopped()
{
    return _midiSeq->isSeqStopped();
}

bool MidiPlayer::isPlayerPaused()
{
    return _midiSeq->isSeqPaused();
}

bool MidiPlayer::isPlayerFinished()
{
    return _midiSeq->isSeqFinished();
}

PlayerState MidiPlayer::playerState()
{
    if (isPlayerFinished())
        return PlayerState::Finished;
    else if (isPlayerPlaying())
        return PlayerState::Playing;
    else if (isPlayerPaused())
        return PlayerState::Paused;
    else
        return PlayerState::Stopped;
}

long MidiPlayer::durationMs()
{
    return _midiSeq->durationMs();
}

long MidiPlayer::positionMs()
{
    return _midiSeq->positionMs();
}

int MidiPlayer::durationTick()
{
    return _midiSeq->durationTick();
}

int MidiPlayer::positionTick()
{
    return _midiSeq->positionTick();
}

int MidiPlayer::bpmSpeed()
{
    return _midiSeq->bpmSpeed();
}

int MidiPlayer::currentBpm()
{
    return _midiSeq->currentBpm();
}

int MidiPlayer::currentBeat()
{
    return _midiSeq->currentBeat();
}

int MidiPlayer::beatCount()
{
    return _midiSeq->beatCount();
}

bool MidiPlayer::setMidiOut(int portNumber)
{
    if (portNumber != -1 && portNumber >= midiDevices().size())
        return false;

    if (!isPlayerStopped())
        stop(true);

    int oldPort = _midiPortNum;
    bool result = false;

    if (portNumber == -1) {
        _midiSynth->open();
        _midiSynth->setVolume(synthGain());
        _midiPortNum = -1;
        result = true;
    } else {
        QMutexLocker lk(&_outsMx);
        MidiOut *out = openOut(portNumber);
        result = out != nullptr;
        _midiPortNum = result ? portNumber : _midiPortNum;
    }

    QMutexLocker lk(&_outsMx);
    for (int i=0; i<16; i++) {
        if (_midiChannels[i].port() != oldPort)
            continue;
        _midiChannels[i].setPort(_midiPortNum);
    }

    calculateUsedPort();

    return result;
}

bool MidiPlayer::setMidiIn(int portNumber)
{
    if (portNumber != -1 && portNumber >= midiInDevices().size())
        return false;

    if (portNumber == _midiPortInNum)
        return true;

    _midiPortInNum = portNumber;

    if (portNumber == -1) {
        if (_midiIn != nullptr) {
            _midiIn->closePort();
            delete _midiIn;
            _midiIn = nullptr;
        }
    } else {
        try {
            if (_midiIn == nullptr) {
                _midiIn = new RtMidiIn();
                _midiIn->openPort(portNumber);
                _midiIn->setCallback(&midiIncallback, this);
            } else {
                _midiIn->closePort();
                _midiIn->openPort(portNumber);
            }
        } catch (...) {
            // port busy (e.g. held by the karaoke program): keep the UI alive
            if (_midiIn != nullptr) {
                try { _midiIn->closePort(); } catch (...) {}
                delete _midiIn;
                _midiIn = nullptr;
            }
            _midiPortInNum = -1;
            return false;
        }
    }

    return true;
}

bool MidiPlayer::load(const QString &file, bool seekFileChunkID)
{
    QFile input(file);
    return load(input, seekFileChunkID);
}

bool MidiPlayer::load(QIODevice &file, bool seekFileChunkID)
{
    if (!isPlayerStopped())
        stop(true);

    _midiSeq->deleteLater();
    _midiSeq = new MidiSequencer();

    connect(_midiSeq, SIGNAL(playingEvent(MidiEvent)),
            this, SLOT(sendEvent(MidiEvent)), Qt::DirectConnection);
    connect(_midiSeq, SIGNAL(bpmChanged(int)),
            this, SLOT(onSeqBpmChanged(int)), Qt::DirectConnection);
    connect(_midiSeq, SIGNAL(finished()),
            this, SLOT(onSeqFinished()), Qt::DirectConnection);
    connect(_midiSeq, SIGNAL(medleyCountIn(int,int,int,int)),
            this, SIGNAL(medleyCountIn(int,int,int,int)), Qt::DirectConnection);
    connect(_midiSeq, SIGNAL(endApproaching(double)),
            this, SLOT(onSeqEndApproaching(double)), Qt::DirectConnection);
    connect(_midiSeq, SIGNAL(drumHoldChanged(int)), this, SIGNAL(drumHoldChanged(int)));

    if (!_midiSeq->load(file, seekFileChunkID))
        return false;

    if (_useMedley)
        _midiSeq->midiFile()->setSingleTempo(true);

    _midiTranspose = 0;

    for (int i=0; i<16; i++) {
        bool isLockVol = _midiChannels[i].isLockVol();
        int lockVol = _midiChannels[i].volume();
        _midiChannels[i].setInstrument(0);
        _midiChannels[i].setVolume(isLockVol ? lockVol : 100);
        _midiChannels[i].setPan(64);
        _midiChannels[i].setReverb(0);
        _midiChannels[i].setChorus(0);
        _midiChannels[i].setInstrumentType(InstrumentType::Piano);
    }
    _midiChannels[9].setInstrumentType(InstrumentType::PercussionEtc);

    _midiSynth->compactSoundfont();

    emit loaded();

    return true;
}

void MidiPlayer::play()
{
    if (isPlayerStopped()) {
        sendResetAllControllers();
        MidiEvent ev;
        ev.setEventType(MidiEventType::ProgramChange);
        ev.setChannel(9);
        if (_lockDrum) {
            ev.setData1(_lockDrumNumber);
        } else {
            ev.setData1(0);
        }
        _songDrumProgram = 0;
        sendEvent(ev);
        emit sendedEvent(ev);
    }
    _midiSeq->start(QThread::TimeCriticalPriority);
}

void MidiPlayer::stop(bool resetPos)
{
    if (isPlayerStopped())
        return;

    _midiSeq->stop(resetPos);
    if (_midiSeqTemp != nullptr && _midiSeqTemp->isRunning())
        _midiSeqTemp->stop(true);   // next medley song was pre-started

    sendAllNotesOff();
}

void MidiPlayer::setVolume(int v)
{
    if (v < 0) _volume = 0;
    else if (v > 100) _volume = 100;
    else _volume = v;

    _midiSynth->setVolume(synthGain());
    QMutexLocker lk(&_outsMx);
    for (MidiOut *out : _midiOuts.values()) {
        if (!out) continue;
        out->setVolume(qMin(1.0f, effectiveGain()));
    }
}

void MidiPlayer::setFadeGain(float f)
{
    _fade = qBound(0.0f, f, 1.0f);
    if (_midiSynth->isOpened())
        _midiSynth->setVolume(synthGain());
}

void MidiPlayer::setVolume(int ch, int v)
{
    if (ch < 0 || ch > 15)
        return;

    int vl = 0;
    if (v > 127) vl = 127;
    else if (v < 0) vl = 0;
    else vl = v;

    MidiEvent evt;
    evt.setChannel(ch);
    evt.setEventType(MidiEventType::Controller);
    evt.setData1(7);
    evt.setData2(vl);

    // when lock ch volume ch info is not set
    _midiChannels[ch].setVolume(vl);

    sendEvent(evt);
}

void MidiPlayer::setInstrument(int ch, int i)
{
    if (ch < 0 || ch > 15)
        return;

    int v = 0;
    if (i > 127) v = 127;
    else if (i < 0) v = 0;
    else v = i;

    _midiSynth->sendProgramChange(ch, v);
    QMutexLocker lk(&_outsMx);
    for (MidiOut *out : _midiOuts.values()) {
        if (!out) continue;
        out->sendProgramChange(ch, v);
    }

    _midiChannels[ch].setInstrument(v);
    _midiChannels[ch].setInstrumentType(MidiHelper::getInstrumentType(v));
}

void MidiPlayer::setMute(int ch, bool mute)
{
    if (ch < 0 || ch > 15)
        return;

    if (mute == _midiChannels[ch].isMute())
        return;

    _midiChannels[ch].setMute(mute);

    if (mute)
        sendAllNotesOff(ch);
}

void MidiPlayer::setSolo(int ch, bool solo)
{
    if (ch < 0 || ch > 15)
        return;

    if (solo == _midiChannels[ch].isSolo())
        return;

    _midiChannels[ch].setSolo(solo);

    bool us = false;
    for (int i=0; i<16; i++) {
        if (_midiChannels[i].isSolo()) {
            us = true;
        } else {
            sendAllNotesOff(i);
        }
    }

    _useSolo = us;

    if (isPlayerPlaying()) {
        for (int i=0; i<16; i++) {
            if (_midiChannels[i].isSolo()) {
                continue;
            }
            sendAllNotesOff(i);
        }
    }
}

void MidiPlayer::setPan(int ch, int v)
{
    if (ch < 0 || ch > 15)
        return;

    int vl = 0;
    if (v > 127) vl = 127;
    else if (v < 0) vl = 0;
    else vl = v;

    MidiEvent evt;
    evt.setChannel(ch);
    evt.setEventType(MidiEventType::Controller);
    evt.setData1(10);
    evt.setData2(vl);

    sendEvent(evt);
}

void MidiPlayer::setReverb(int ch, int v)
{
    if (ch < 0 || ch > 15)
        return;

    int vl = 0;
    if (v > 127) vl = 127;
    else if (v < 0) vl = 0;
    else vl = v;

    MidiEvent evt;
    evt.setChannel(ch);
    evt.setEventType(MidiEventType::Controller);
    evt.setData1(91);
    evt.setData2(vl);

    sendEvent(evt);
}

void MidiPlayer::setChorus(int ch, int v)
{
    if (ch < 0 || ch > 15)
        return;

    int vl = 0;
    if (v > 127) vl = 127;
    else if (v < 0) vl = 0;
    else vl = v;

    MidiEvent evt;
    evt.setChannel(ch);
    evt.setEventType(MidiEventType::Controller);
    evt.setData1(93);
    evt.setData2(vl);

    sendEvent(evt);
}

void MidiPlayer::setLockVolume(int ch, bool lock)
{
    if (ch < 0 || ch > 15)
        return;

    _midiChannels[ch].setLockVol(lock);
}

void MidiPlayer::setPositionTick(int t)
{
    _midiSeq->setPositionTick(t);
}

void MidiPlayer::setTranspose(int t)
{
    if (_midiTranspose == -12 || _midiTranspose == 12)
        return;

    _midiTranspose = t;

    if (isPlayerPlaying()) {
        for (int i=0; i<16; i++) {
            if (i == 9)
                continue;
            sendAllNotesOff(i);
        }
    }
}

void MidiPlayer::setBpmSpeed(int sp)
{
    _midiSeq->setBpmSpeed(sp);
}

void MidiPlayer::setLockDrum(bool lock, int number)
{
    _lockDrum = lock;
    _lockDrumNumber = number;
    if (_midiSynth)
        _midiSynth->setLockedDrumKit(lock ? number : -1);

    if (!isPlayerStopped()) {
        // locked: switch to the chosen kit now; unlocked: go back to the kit the song asked for
        const int songKit = _songDrumProgram;   // (the event below must not overwrite it)
        MidiEvent ev;
        ev.setEventType(MidiEventType::ProgramChange);
        ev.setChannel(9);
        ev.setData1(lock ? number : songKit);
        sendEvent(ev);
        emit sendedEvent(ev);
        _songDrumProgram = songKit;
    }
}

void MidiPlayer::setLockSnare(bool lock, int number)
{
    if ( !isSnareNumber(number) )
        return;

    _lockSnare = lock;
    _lockSnareNumber = number;

    if (isPlayerPlaying()) {
        sendAllNotesOff(9);
    }
}

void MidiPlayer::setLockKick(bool lock, int number)
{
    if ( !isKickNumber(number) )
        return;

    _lockKick = lock;
    _lockKickNumber = number;

    if (isPlayerPlaying()) {
        sendAllNotesOff(9);
    }
}

void MidiPlayer::setLockBass(bool lock, int number)
{
    if ( !isBassInstrument(number) )
        return;

    _lockBass = lock;
    _lockBassBumber = number;

    if (isPlayerStopped())
        return;

    if (lock) {
        for (int i=0; i<16; i++) {
            if (i == 9 || !isBassInstrument(_midiChannels[i].instrument()))
                continue;   // channel 10 is the drums: program 32-39 there is a drum kit, not a bass
            MidiEvent ev;
            ev.setEventType(MidiEventType::ProgramChange);
            ev.setChannel(i);
            ev.setData1(number);
            sendEvent(ev);
            emit sendedEvent(ev);
        }
    }
}

void MidiPlayer::setMapChannelOutput(int ch, int port)
{
    if (port != -1 && port >= midiDevices().size())
        return;

    QMutexLocker lk(&_outsMx);
    if (port == _midiChannels[ch].port())
        return;

    if (port == -1)
    {
        if (!_midiSynth->isOpened()) {
            _midiSynth->open();
            _midiSynth->setVolume(synthGain());
        }

        if (!this->isPlayerStopped()) {
            _midiSynth->sendProgramChange(ch, _midiChannels[ch].instrument());
            _midiSynth->sendController(ch, 7, _midiChannels[ch].volume());
            _midiSynth->sendController(ch, 10, _midiChannels[ch].pan());
            _midiSynth->sendController(ch, 91, _midiChannels[ch].reverb());
            _midiSynth->sendController(ch, 93, _midiChannels[ch].chorus());
        }
    }
    else
    {
        MidiOut *out = openOut(port);
        if (!out)
            return;             // missing / busy port: the channel keeps its output

        if (!this->isPlayerStopped()) {
            out->sendProgramChange(ch, _midiChannels[ch].instrument());
            out->sendController(ch, 7, _midiChannels[ch].volume());
            out->sendController(ch, 10, _midiChannels[ch].pan());
            out->sendController(ch, 91, _midiChannels[ch].reverb());
            out->sendController(ch, 93, _midiChannels[ch].chorus());
        }
    }

    if (isPlayerPlaying()) {
        _midiChannels[ch].setChangingPort(true);
        sendAllNotesOff(ch);
        _midiChannels[ch].setPort(port);
        _midiChannels[ch].setChangingPort(false);
    } else {
        _midiChannels[ch].setPort(port);
    }

    this->calculateUsedPort();
}

// opens (or reuses) the output for a port number; nullptr when it can not be opened. _outsMx held.
MidiOut *MidiPlayer::openOut(int port)
{
    MidiOut *out = _midiOuts.value(port, nullptr);
    if (out && !out->hasFailed())
        return out;
    if (out) {                      // a dead handle (the port went away and came back): open again
        out->closePort();
        delete _midiOuts.take(port);
    }
    const QStringList names = midiDevices();
    out = new MidiOut();
    if (!out->openSafe(port, port < names.size() ? names[port] : QString())) {
        delete out;
        return nullptr;
    }
    out->setVolume(qMin(1.0f, effectiveGain()));
    _midiOuts[port] = out;
    return out;
}

void MidiPlayer::setChannelDual(int ch, bool dual)
{
    if (ch < 0 || ch >= 16)
        return;
    QMutexLocker lk(&_outsMx);
    if (_chDual[ch] == dual)
        return;
    if (!dual && _midiChannels[ch].port() != -1)
        _midiSynth->sendAllNotesOff(ch);            // the synth stops playing this channel
    _chDual[ch] = dual;
    if (dual && !_midiSynth->isOpened()) {
        _midiSynth->open();
        _midiSynth->setVolume(synthGain());
    }
    if (dual && !isPlayerStopped()) {               // the synth needs the channel's sound now
        _midiSynth->sendProgramChange(ch, _midiChannels[ch].instrument());
        _midiSynth->sendController(ch, 7, _midiChannels[ch].volume());
        _midiSynth->sendController(ch, 10, _midiChannels[ch].pan());
    }
    calculateUsedPort();
}

QString MidiPlayer::channelPortName(int ch)
{
    QMutexLocker lk(&_outsMx);
    MidiOut *o = (ch >= 0 && ch < 16) ? outFor(ch) : nullptr;
    return o ? o->portName() : QString();
}

bool MidiPlayer::setMidiOutLive(int portNumber)
{
    QMutexLocker lk(&_outsMx);
    if (portNumber == -1) {
        if (!_midiSynth->isOpened()) {
            _midiSynth->open();
            _midiSynth->setVolume(synthGain());
        }
    } else if (!openOut(portNumber)) {
        return false;
    }
    _midiPortNum = portNumber;
    calculateUsedPort();
    return true;
}

void MidiPlayer::reopenFailedOutputs()
{
    QMutexLocker lk(&_outsMx);
    QStringList names;
    for (int port : _midiOuts.keys()) {
        MidiOut *o = _midiOuts.value(port);
        if (!o || !o->hasFailed())
            continue;
        if (names.isEmpty())
            names = midiDevices();
        if (port < names.size() && names[port] == o->portName()) {
            try { o->closePort(); } catch (...) {}
            o->openSafe(port, o->portName());
            o->setVolume(qMin(1.0f, effectiveGain()));
        }
    }
}

bool MidiPlayer::hasFailedOutput()
{
    QMutexLocker lk(&_outsMx);
    for (MidiOut *o : _midiOuts.values())
        if (o && o->hasFailed())
            return true;
    return false;
}

void MidiPlayer::receiveMidiIn(std::vector<unsigned char> *message)
{
    _midiInEvent.setMessage(message);
    this->sendEvent(_midiInEvent);
}

void MidiPlayer::setUseMedley(bool use)
{
    if (use == _useMedley)
        return;

    _useMedley = use;

    if (!_useMedley)
        _medleyId = "";
}

void MidiPlayer::setMedleyBPM(int bpm)
{
    if (bpm == _medleyBPM)
        return;

    _medleyBPM = bpm;
}

void MidiPlayer::loadMedleySettings()
{
    QSettings s(Config::CONFIG_APP_FILE_PATH, QSettings::IniFormat);
    s.beginGroup("Medley");
    // Medley always starts OFF (like eXtreme: Ctrl+[ / F11 turns it on each session).
    // Remembering "on" made every song after a restart play at the locked medley tempo.
    _useMedley = false;
    _medleyPreset = s.value("Preset", 0).toInt();
    _medleyKeepFarSongs = s.value("KeepFarSongs", true).toBool();
    _medleyBPM = s.value("BPM", 120).toInt();
    _medleyTempoMode = s.value("TempoMode", 0).toInt();
    _medleyTransitionBars = s.value("TransitionBars", 1).toInt();
    _medleyFillPattern = s.value("FillPattern", 0).toInt();
    _medleyFillVolume = s.value("FillVolume", 100).toInt();
    _medleyAutoCutOutro = s.value("AutoCutOutro", true).toBool();
    _medleyWaitBars = s.value("WaitBars", 1).toInt();
    _medleyQuantizeBar = s.value("QuantizeBar", true).toBool();
    _medleySkipIntro = s.value("SkipIntro", true).toBool();
    _medleyPreserveEffectsTail = s.value("PreserveEffectsTail", true).toBool();
    _medleyPreBufferSec = s.value("PreBufferSec", 20).toInt();
    _medleyAudioCrossfadeSec = s.value("AudioCrossfadeSec", 3.0).toDouble();
    _medleyAudioCurve = s.value("AudioCurve", 0).toInt();
    _medleyAudioThresholdDb = s.value("AudioThresholdDb", -32).toInt();
    _medleyAudioAutoCue = s.value("AudioAutoCue", true).toBool();
    _medleyAudioNormalize = s.value("AudioNormalize", false).toBool();
    s.endGroup();
}

void MidiPlayer::saveMedleySettings()
{
    QSettings s(Config::CONFIG_APP_FILE_PATH, QSettings::IniFormat);
    s.beginGroup("Medley");
    s.setValue("Enable", _useMedley);
    s.setValue("Preset", _medleyPreset);
    s.setValue("KeepFarSongs", _medleyKeepFarSongs);
    s.setValue("BPM", _medleyBPM);
    s.setValue("TempoMode", _medleyTempoMode);
    s.setValue("TransitionBars", _medleyTransitionBars);
    s.setValue("FillPattern", _medleyFillPattern);
    s.setValue("FillVolume", _medleyFillVolume);
    s.setValue("AutoCutOutro", _medleyAutoCutOutro);
    s.setValue("WaitBars", _medleyWaitBars);
    s.setValue("QuantizeBar", _medleyQuantizeBar);
    s.setValue("SkipIntro", _medleySkipIntro);
    s.setValue("PreserveEffectsTail", _medleyPreserveEffectsTail);
    s.setValue("PreBufferSec", _medleyPreBufferSec);
    s.setValue("AudioCrossfadeSec", _medleyAudioCrossfadeSec);
    s.setValue("AudioCurve", _medleyAudioCurve);
    s.setValue("AudioThresholdDb", _medleyAudioThresholdDb);
    s.setValue("AudioAutoCue", _medleyAudioAutoCue);
    s.setValue("AudioNormalize", _medleyAudioNormalize);
    s.endGroup();
}


int MidiPlayer::fitLockedBpm(int lockBpm, int songBpm, bool keepFar)
{
    if (lockBpm <= 0 || songBpm <= 0)
        return songBpm;
    // "Keep far songs" unticked = the operator wants every song at this tempo (a 120 BPM song
    // plays at 145). A slow song (65% of the lock or less) plays at half of it: the same drum
    // pulse, but not twice its own speed (a 69 BPM ballad at 142 sounded rushed).
    if (!keepFar) {
        const int half = int(lockBpm * 0.5 + 0.5);
        return (songBpm <= lockBpm * 0.65 && half >= 30) ? half : lockBpm;
    }
    // Ticked: a slow song uses half the lock (same pulse, keeps its feel), a very fast
    // one double; a song far from both keeps its own tempo.
    int best = lockBpm;
    double bestDiff = 1e9;
    for (double f : {1.0, 0.5, 2.0}) {
        const int cand = int(lockBpm * f + 0.5);
        if (cand < 30 || cand > 260)
            continue;
        const double diff = qAbs(std::log(double(cand) / songBpm));
        if (diff < bestDiff) { bestDiff = diff; best = cand; }
    }
    // More than ~15% away even at half/double: forcing it would change the song's
    // feel (e.g. a 115 BPM ballad pushed to 145), so it keeps its own tempo.
    if (keepFar && bestDiff > std::log(1.15))
        return songBpm;
    return best;
}

bool MidiPlayer::loadNextMedley(const QString &file, int cutStartBar, int cutEndBar, int midiSpeed, int transpose)
{
    if (!_useMedley)
        return false;

    MidiSequencer::timingLog(QString("next song queued: %1").arg(QFileInfo(file).fileName()));

    // Prepare the new song fully before it becomes the next song, so the playing
    // song's thread never sees a half-made (or failed) sequencer.
    MidiSequencer *seq = new MidiSequencer();
    if (!seq->load(file, true) || seq->midiFile()->events().isEmpty()) {
        MidiSequencer::timingLog(QString("next song could not be loaded: %1").arg(QFileInfo(file).fileName()));
        delete seq;
        unloadNextMedley();
        return false;
    }

    seq->midiFile()->setSingleTempo(true);

    const int sourceBpm = seq->currentBpm();
    // Easy Medley's 0 BPM mode keeps each queued song at its own tempo.
    // midiSpeed is the per-song adjustment set from the playlist.
    const int songBpm = qBound(20, sourceBpm + midiSpeed, 250);
    const int targetBpm = _medleyBPM > 0 ? fitLockedBpm(_medleyBPM, songBpm, _medleyKeepFarSongs) : songBpm;
    MidiSequencer::timingLog(QString("tempo: song %1 BPM, lock %2 -> plays at %3 BPM")
                             .arg(songBpm).arg(_medleyBPM).arg(targetBpm));
    seq->setBpmSpeed(targetBpm - sourceBpm);

    seq->setCutStartBar(cutStartBar);
    seq->setCutEndBar(cutEndBar);
    seq->setMedleyTransition(true, _medleyTransitionBars, _medleyFillPattern, targetBpm, _medleyFillVolume, _medleyTempoMode, _medleyPreserveEffectsTail);

    MidiSequencer *old = nullptr;
    {
        QMutexLocker lock(&_medleyMutex);
        old = _midiSeqTemp;
        _midiSeqTemp = seq;
        _midiTransposeTemp = transpose;
    }
    delete old;     // outside the lock: its stop() waits for its thread
    return true;
}

void MidiPlayer::unloadNextMedley()
{
    MidiSequencer *old = nullptr;
    {
        QMutexLocker lock(&_medleyMutex);
        old = _midiSeqTemp;
        _midiSeqTemp = nullptr;
        _midiTransposeTemp = 0;
    }
    delete old;     // outside the lock: its stop() waits for its thread
}

void MidiPlayer::sendEvent(MidiEvent e)
{
    _playingEventPtr = &e;

    if (e.eventType() == MidiEventType::Controller
        || e.eventType() == MidiEventType::ProgramChange) {
        sendEventToDevices(e);
    } else {
        if (_midiChannels[e.channel()].isMute() == false) {
            if (_useSolo) {
                if (_midiChannels[e.channel()].isSolo()) {
                    sendEventToDevices(e);
                }
            } else {
                sendEventToDevices(e);
            }
        }
    }

    emit sendedEvent(*_playingEventPtr);
}

void MidiPlayer::onSeqFinished()
{
    // Only the current song's thread may drive the hand-off (a pre-started next
    // song that gets stopped/deleted also emits finished()).
    // (sender() is unreliable for direct connections from another thread; the
    // sequencer *is* the emitting thread, so compare against the current thread.)
    // MainWindow::onPlayerThreadFinished() also calls this directly from the GUI thread.
    if (QThread::currentThread() != static_cast<QThread*>(_midiSeq)
        && QThread::currentThread() != QCoreApplication::instance()->thread())
        return;

    if (_useMedley) {
        // Take the next song under the lock (after the thread check above, and no
        // delete while holding it), then hand off with our own pointer.
        MidiSequencer *next = nullptr;
        int nextTranspose = 0;
        if (_midiSeq->isSeqFinished()) {
            QMutexLocker lock(&_medleyMutex);
            next = _midiSeqTemp;
            nextTranspose = _midiTransposeTemp;
            _midiSeqTemp = nullptr;
            _midiTransposeTemp = 0;
        }
        if (next != nullptr) {
            const bool preStarted = next->isRunning();
            if (!preStarted) {
                next->setOutgoingGroove(_midiSeq->extractOutgoingGroove());
                next->setMedleyFromBpm(_midiSeq->currentBpm());
                next->setMedleyStartClockMs(_midiSeq->idealEndClockMs());
            }
            _midiSeq->deleteLater();
            _midiSeq = next;

            if (!preStarted)
                connectSequencer(_midiSeq);

            _midiTranspose = nextTranspose;

            // Do NOT call compactSoundfont() during medley transition to prevent audio stutter!
            emit nextMedleyStarted();
            if (!preStarted)
                _midiSeq->start(QThread::TimeCriticalPriority);
            emit nextMedleyAfterStarted();
        } else if (_midiSeq->isSeqFinished()) {
            emit finished();
        }
    } else {
        emit finished();
    }
}

void MidiPlayer::connectSequencer(MidiSequencer *seq)
{
    connect(seq, SIGNAL(playingEvent(MidiEvent)),
            this, SLOT(sendEvent(MidiEvent)), Qt::DirectConnection);
    connect(seq, SIGNAL(bpmChanged(int)),
            this, SLOT(onSeqBpmChanged(int)), Qt::DirectConnection);
    connect(seq, SIGNAL(finished()),
            this, SLOT(onSeqFinished()), Qt::DirectConnection);
    connect(seq, SIGNAL(medleyCountIn(int,int,int,int)),
            this, SIGNAL(medleyCountIn(int,int,int,int)), Qt::DirectConnection);
    connect(seq, SIGNAL(endApproaching(double)),
            this, SLOT(onSeqEndApproaching(double)), Qt::DirectConnection);
    connect(seq, SIGNAL(drumHoldChanged(int)), this, SIGNAL(drumHoldChanged(int)));
}

void MidiPlayer::toggleDrumHold()
{
    if (_midiSeq)
        _midiSeq->toggleDrumHold();
}

bool MidiPlayer::isDrumHoldOn() const
{
    return _midiSeq && _midiSeq->isDrumHoldOn();
}

// The current song is ~0.4 s from its cut-out point: start the next medley song's
// thread now. It prepares everything and waits for the exact end moment, so thread
// start-up time can no longer delay the first drum hit of the bridge.
void MidiPlayer::onSeqEndApproaching(double endClockMs)
{
    if (QThread::currentThread() != static_cast<QThread*>(_midiSeq) || !_useMedley)
        return;
    // Held while starting it, so MedleyLoader can't swap it out half way.
    QMutexLocker lock(&_medleyMutex);
    MidiSequencer *next = _midiSeqTemp;
    if (next == nullptr || next->isRunning() || !next->isMedleyTransition())
        return;
    next->setOutgoingGroove(_midiSeq->extractOutgoingGroove());
    _midiSeq->setEndHitHold(next->medleyTransitionBars() > 0);
    next->setMedleyFromBpm(_midiSeq->currentBpm());
    next->setMedleyStartClockMs(endClockMs);
    connectSequencer(next);
    next->start(QThread::TimeCriticalPriority);
}

void MidiPlayer::onSeqBpmChanged(int bpm)
{
    emit bpmChanged(bpm);
}


void MidiPlayer::sendEventToDevices(MidiEvent evt)
{
    QMutexLocker lk(&_outsMx);
    MidiEvent *e = &evt;
    int ch = e->channel();

    switch (e->eventType()) {
        case MidiEventType::NoteOff: {
            int n = getNoteNumberToPlay(ch, e->data1());
            if (toSynth(ch))
                _midiSynth->sendNoteOff(ch, n, e->data2());
            if (MidiOut *o = outFor(ch))
                o->sendNoteOff(ch, n, e->data2());
            break;
        }
        case MidiEventType::NoteOn: {
            if (_midiChannels[ch].isChangingPort())
                break;
            int n = getNoteNumberToPlay(ch, e->data1());
            if (toSynth(ch))
                _midiSynth->sendNoteOn(ch, n, e->data2());
            if (MidiOut *o = outFor(ch))
                o->sendNoteOn(ch, n, e->data2());
            break;
        }
        case MidiEventType::NoteAftertouch: {
            int n = getNoteNumberToPlay(ch, e->data1());
            if (toSynth(ch))
                _midiSynth->sendNoteAftertouch(ch, n, e->data2());
            if (MidiOut *o = outFor(ch))
                o->sendNoteAftertouch(ch, n, e->data2());
            break;
        }
        case MidiEventType::Controller: {
            switch (e->data1()) {
            case 7: {
                if (_midiChannels[ch].isLockVol()) {
                    _tempEvent = *e;
                    _tempEvent.setData2(_midiChannels[ch].volume());
                    _playingEventPtr = &_tempEvent;
                    e = &_tempEvent;
                } else {
                    _midiChannels[ch].setVolume(e->data2());
                }
                break;
            }
            case 10: _midiChannels[ch].setPan(e->data2()); break;
            case 91: _midiChannels[ch].setReverb(e->data2()); break;
            case 93: _midiChannels[ch].setChorus(e->data2()); break;
            default: break;
            }

            if (toSynth(ch))
                _midiSynth->sendController(ch, e->data1(), e->data2());
            if (MidiOut *o = outFor(ch))
                o->sendController(ch, e->data1(), e->data2());
            break;
        }
        case MidiEventType::ProgramChange: {
            int programe = e->data1();
            if (ch == 9)
                _songDrumProgram = programe;
            if (ch == 9 && _lockDrum) {
                programe = _lockDrumNumber;
                _tempEvent = *e;
                _tempEvent.setData1(programe);
                _playingEventPtr = &_tempEvent;
            }
            if (ch != 9 && isBassInstrument(e->data1()) && _lockBass) {
                programe = _lockBassBumber;
                _tempEvent = *e;
                _tempEvent.setData1(programe);
                _playingEventPtr = &_tempEvent;
            }

            _midiChannels[ch].setInstrument(programe);
            if (ch != 9) {
                _midiChannels[ch].setInstrumentType(MidiHelper::getInstrumentType(programe));
            }

            if (toSynth(ch))
                _midiSynth->sendProgramChange(ch, programe);
            if (MidiOut *o = outFor(ch))
                o->sendProgramChange(ch, programe);
            break;
        }
        case MidiEventType::ChannelAftertouch: {
            if (toSynth(ch))
                _midiSynth->sendChannelAftertouch(ch, e->data1());
            if (MidiOut *o = outFor(ch))
                o->sendChannelAftertouch(ch, e->data1());
            break;
        }
        case MidiEventType::PitchBend: {
            if (toSynth(ch))
                _midiSynth->sendPitchBend(ch, e->data1());
            if (MidiOut *o = outFor(ch))
                o->sendPitchBend(ch, e->data1());
            break;
        }
        default:
            break;
    }
}

void MidiPlayer::sendAllNotesOff(int ch)
{
    QMutexLocker lk(&_outsMx);
    if (toSynth(ch))
        _midiSynth->sendAllNotesOff(ch);
    if (MidiOut *o = outFor(ch))
        o->sendAllNotesOff(ch);
}

void MidiPlayer::sendAllNotesOff()
{
    for (int i=0; i<16; i++) {
        this->sendAllNotesOff(i);
    }
}

void MidiPlayer::sendAllSoundOff(int ch)
{
    QMutexLocker lk(&_outsMx);
    if (toSynth(ch))
        _midiSynth->sendController(ch, 120, 0);
    if (MidiOut *o = outFor(ch))
        o->sendController(ch, 120, 0);
}

void MidiPlayer::sendAllSoundOff()
{
    for (int i=0; i<16; i++) {
        this->sendAllSoundOff(i);
    }
}

void MidiPlayer::sendResetAllControllers(int ch)
{
    QMutexLocker lk(&_outsMx);
    if (toSynth(ch))
        _midiSynth->sendResetAllControllers(ch);
    if (MidiOut *o = outFor(ch))
        o->sendResetAllControllers(ch);
}

void MidiPlayer::sendResetAllControllers()
{
    for (int i=0; i<16; i++) {
        sendResetAllControllers(i);
    }
}

int MidiPlayer::getNoteNumberToPlay(int ch, int defaultNote)
{
    int n = 0;
    if (ch == 9) {
        if (isSnareNumber(defaultNote) && _lockSnare)
            n = _lockSnareNumber;
        else if (isKickNumber(defaultNote) && _lockKick)
            n = _lockKickNumber;
        else
            n = defaultNote;
    }
    else {
        n = defaultNote + _midiTranspose;
        // transposing down can push bass notes below the lowest note the soundfont's bass has samples for
        // (silent bass in some songs): bring them back up by whole octaves
        if (_midiTranspose < 0 && defaultNote >= 28 && isBassInstrument(_midiChannels[ch].instrument())) {
            while (n < 28)
                n += 12;
        }
    }
    return n;
}

void MidiPlayer::calculateUsedPort()
{
    // calculate used port
    // list port all channel
    QMutexLocker lk(&_outsMx);
    bool usedSynth = false;
    QList<int> usedPort;
    for (int i=0; i<16; i++) {
        int p = _midiChannels[i].port();
        usedPort.append(p);
        if (p == -1 || _chDual[i])
            usedSynth = true;
    }

    // remove port not used
    if (!usedSynth) {
        _midiSynth->close();
    }
    for (int pNumber : _midiOuts.keys()) {

        if (usedPort.indexOf(pNumber) != -1)
            continue;

        _midiOuts[pNumber]->closePort();;
        delete _midiOuts.take(pNumber);
    }
}

void midiIncallback(double deltatime, std::vector<unsigned char> *message, void *userData)
{
    if (message->size() < 2)
        return;

    if ((message->at(0) & 0xF0) != 0xF0) {

        ((MidiPlayer*)(userData))->receiveMidiIn(message);

    }
}
