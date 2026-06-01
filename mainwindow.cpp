#include "mainwindow.h"
#include "ui_mainwindow.h"

#include <QtCharts/QChartView>
#include <QtCharts/QValueAxis>

#include <QAudio>
#include <QAudioDevice>
#include <QAudioSink>
#include <QAudioSource>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMediaDevices>
#include <QMessageBox>
#include <QColor>
#include <QPalette>
#include <QBrush>
#include <QPainter>
#include <QPlainTextEdit>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTextCursor>
#include <QTextStream>
#include <QTimer>
#include <QSpinBox>
#include <QVariant>
#include <QMutex>
#include <QMutexLocker>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>

#if defined(USE_LOCAL_RVC)
#include "local_onnx_backend.h"
#endif

#if defined(Q_OS_WIN) && defined(open)
#undef open
#endif

namespace {

QtMessageHandler s_prevQtMsgHandler = nullptr;
MainWindow *s_mainWindowForQtLog = nullptr;
bool s_fileQtLogEnabled = false;
QString s_fileQtLogPath;
QMutex s_fileQtLogMutex;

void appendQtLogToFile(const QString &line)
{
    if (!s_fileQtLogEnabled || s_fileQtLogPath.isEmpty())
        return;

    QMutexLocker locker(&s_fileQtLogMutex);
    QFile file(s_fileQtLogPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
        return;

    QTextStream out(&file);
    out << line << '\n';
}

void initializeQtLogFileConfig()
{
    const QString cfgPath =
        QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("config.json"));

    auto writeDefaultConfigJson = [&cfgPath]() {
        QJsonObject logging;
        logging.insert(QStringLiteral("enabled"), false);
        logging.insert(QStringLiteral("file"), QStringLiteral("qt_debug.log"));
        QJsonObject root;
        root.insert(QStringLiteral("logging"), logging);
        const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);

        QFile out(cfgPath);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Text))
            return;
        out.write(bytes);
        out.close();
    };

    if (!QFileInfo::exists(cfgPath)) {
        writeDefaultConfigJson();
    }

    QFile in(cfgPath);
    if (!in.open(QIODevice::ReadOnly | QIODevice::Text)) {
        s_fileQtLogEnabled = false;
        s_fileQtLogPath.clear();
        return;
    }

    const QJsonDocument doc = QJsonDocument::fromJson(in.readAll());
    in.close();

    if (!doc.isObject()) {
        s_fileQtLogEnabled = false;
        s_fileQtLogPath.clear();
        return;
    }

    const QJsonObject root = doc.object();
    const QJsonObject logging = root.value(QStringLiteral("logging")).toObject();
    const bool enabled = logging.value(QStringLiteral("enabled")).toBool();
    s_fileQtLogEnabled = enabled;
    if (!enabled) {
        s_fileQtLogPath.clear();
        return;
    }

    QString fileName = logging.value(QStringLiteral("file")).toString().trimmed();
    if (fileName.isEmpty())
        fileName = QStringLiteral("qt_debug.log");
    const QFileInfo fileInfo(fileName);
    s_fileQtLogPath = fileInfo.isAbsolute()
                          ? fileInfo.absoluteFilePath()
                          : QDir(QCoreApplication::applicationDirPath()).filePath(fileName);
}

void mainWindowQtMessageHandler(QtMsgType type, const QMessageLogContext &context, const QString &msg)
{
    if (s_prevQtMsgHandler)
        s_prevQtMsgHandler(type, context, msg);
    Q_UNUSED(type)
    Q_UNUSED(context)
    appendQtLogToFile(msg);
}

}

namespace {

bool isRealtimeModeCombo(const QComboBox *combo)
{
    if (!combo)
        return true;
    return combo->currentText().compare(QStringLiteral("Live"), Qt::CaseInsensitive) == 0;
}

std::vector<float> pcm16ToFloat(const QByteArray &pcm16)
{
    std::vector<float> out;
    const int sampleCount = pcm16.size() / static_cast<int>(sizeof(int16_t));
    out.reserve(static_cast<size_t>(sampleCount));
    const int16_t *src = reinterpret_cast<const int16_t *>(pcm16.constData());
    for (int i = 0; i < sampleCount; ++i)
        out.push_back(static_cast<float>(src[i]) / 32768.0f);
    return out;
}

std::vector<float> resampleLinear(const std::vector<float> &in, int inRate, int outRate)
{
    if (in.empty() || inRate <= 0 || outRate <= 0 || inRate == outRate)
        return in;
    const size_t outN = static_cast<size_t>(
        std::llround(static_cast<double>(in.size()) * static_cast<double>(outRate) / static_cast<double>(inRate)));
    if (outN == 0)
        return {};
    std::vector<float> out(outN);
    for (size_t i = 0; i < outN; ++i) {
        const double srcPos = static_cast<double>(i) * static_cast<double>(inRate) / static_cast<double>(outRate);
        const size_t i0 = static_cast<size_t>(std::floor(srcPos));
        const size_t i1 = std::min(i0 + 1, in.size() - 1);
        const double t = srcPos - std::floor(srcPos);
        out[i] = static_cast<float>(in[i0] * (1.0 - t) + in[i1] * t);
    }
    return out;
}

bool softenRealtimeOutput(std::vector<float> &mono, int outRate, float &lastSample, bool &hasLastSample)
{
    if (mono.empty())
        return false;

    constexpr float kRtOutputGain = 0.88f;
    constexpr float kRtSoftClipDrive = 1.35f;
    const float norm = std::tanh(kRtSoftClipDrive);
    for (float &x : mono) {
        const float driven = x * kRtOutputGain;
        x = std::tanh(kRtSoftClipDrive * driven) / norm;
    }

    const int blendCount = std::min(static_cast<int>(mono.size()),
                                    std::max(24, outRate * 3 / 1000));
    bool didEdgeBlend = false;
    if (hasLastSample && blendCount > 0) {
        didEdgeBlend = true;
        for (int i = 0; i < blendCount; ++i) {
            const float t = static_cast<float>(i + 1) / static_cast<float>(blendCount);
            mono[static_cast<size_t>(i)] = (1.0f - t) * lastSample + t * mono[static_cast<size_t>(i)];
        }
    }

    lastSample = mono.back();
    hasLastSample = true;
    return didEdgeBlend;
}

void rtLightDeclickPrefix(std::vector<float> &mono, int outRate)
{
    if (mono.empty())
        return;
    const int n = std::min(static_cast<int>(mono.size()), std::max(16, outRate * 2 / 1000));
    float z = mono[0];
    constexpr float a = 0.994f;
    const float b = 1.0f - a;
    for (int i = 0; i < n; ++i) {
        float &s = mono[static_cast<size_t>(i)];
        z = a * z + b * s;
        s = z;
    }
}

QByteArray encodeForAudioFormat(const std::vector<float> &mono, const QAudioFormat &fmt)
{
    if (mono.empty())
        return {};
    const int ch = qMax(1, fmt.channelCount());
    QByteArray out;
    if (fmt.sampleFormat() == QAudioFormat::Int16) {
        out.resize(static_cast<int>(mono.size()) * ch * static_cast<int>(sizeof(int16_t)));
        int16_t *dst = reinterpret_cast<int16_t *>(out.data());
        for (size_t i = 0; i < mono.size(); ++i) {
            const float x = std::clamp(mono[i], -1.0f, 1.0f);
            const int16_t s = static_cast<int16_t>(std::lround(static_cast<double>(x) * 32767.0));
            for (int c = 0; c < ch; ++c)
                *dst++ = s;
        }
    } else if (fmt.sampleFormat() == QAudioFormat::Float) {
        out.resize(static_cast<int>(mono.size()) * ch * static_cast<int>(sizeof(float)));
        float *dst = reinterpret_cast<float *>(out.data());
        for (size_t i = 0; i < mono.size(); ++i) {
            const float s = std::clamp(mono[i], -1.0f, 1.0f);
            for (int c = 0; c < ch; ++c)
                *dst++ = s;
        }
    }
    return out;
}

static QAudioFormat defaultCaptureFormat(const QAudioDevice &selectedDevice)
{
    QAudioFormat m_audioFormat = selectedDevice.preferredFormat();

    if (!selectedDevice.isFormatSupported(m_audioFormat)) {
        qWarning() << "Audio input device Preferred format is bogus.";

        QAudioFormat format;
        format.setSampleFormat(QAudioFormat::SampleFormat::Int32);
        format.setChannelCount(1);
        format.setSampleRate(48000);

        if (selectedDevice.isFormatSupported(format)) {

            m_audioFormat.setSampleRate(48000);
            m_audioFormat.setChannelCount(1);
            m_audioFormat.setSampleFormat(QAudioFormat::SampleFormat::Int32);

        } else {

            m_audioFormat.setSampleRate(44100);
            m_audioFormat.setChannelCount(1);
            m_audioFormat.setSampleFormat(QAudioFormat::SampleFormat::Int16);
        }
    }

    if (m_audioFormat.sampleFormat() == QAudioFormat::SampleFormat::Float) {
        QAudioFormat format;
        format.setSampleFormat(QAudioFormat::SampleFormat::Int32);
        format.setChannelCount(m_audioFormat.channelCount());
        format.setSampleRate(m_audioFormat.sampleRate());

        if (selectedDevice.isFormatSupported(format)) {

            m_audioFormat.setSampleFormat(QAudioFormat::SampleFormat::Int32);

        } else {

            m_audioFormat.setSampleFormat(QAudioFormat::SampleFormat::Int16);
        }
    }

    return m_audioFormat;
}

static QAudioFormat pickCaptureFormatWithPreference(const QAudioDevice& selectedDevice, int preferHz)
{
    if (preferHz > 0) {
        const QList<QAudioFormat::SampleFormat> order = { QAudioFormat::Int32, QAudioFormat::Int16,
            QAudioFormat::Float };
        for (QAudioFormat::SampleFormat sf : order) {
            QAudioFormat trial;
            trial.setSampleRate(preferHz);
            trial.setChannelCount(1);
            trial.setSampleFormat(sf);
            if (selectedDevice.isFormatSupported(trial)) {
                qDebug() << "[CAP] preferred capture" << preferHz << "Hz format" << static_cast<int>(sf);
                return trial;
            }
        }
        qDebug() << "[CAP] device rejected" << preferHz << "Hz; falling back to generic capture format.";
    }
    return defaultCaptureFormat(selectedDevice);
}

void writeWavHeader(QFile &file, const QAudioFormat &format, qint64 dataSize, const QByteArray &pcmData)
{
    qint32 sampleRate = format.sampleRate();
    qint16 numChannels = format.channelCount();
    qint16 bitsPerSample = format.bytesPerSample() * 8;
    qint32 byteRate = sampleRate * numChannels * (bitsPerSample / 8);
    qint16 blockAlign = numChannels * (bitsPerSample / 8);
    qint16 audioFormatValue = 1;

    QByteArray header;
    header.append("RIFF");
    qint32 chunkSize = static_cast<qint32>(dataSize) + 36;
    header.append(reinterpret_cast<const char *>(&chunkSize), sizeof(chunkSize));
    header.append("WAVE");
    header.append("fmt ");
    qint32 subchunk1Size = 16;
    header.append(reinterpret_cast<const char *>(&subchunk1Size), sizeof(subchunk1Size));
    header.append(reinterpret_cast<const char *>(&audioFormatValue), sizeof(audioFormatValue));
    header.append(reinterpret_cast<const char *>(&numChannels), sizeof(numChannels));
    header.append(reinterpret_cast<const char *>(&sampleRate), sizeof(sampleRate));
    header.append(reinterpret_cast<const char *>(&byteRate), sizeof(byteRate));
    header.append(reinterpret_cast<const char *>(&blockAlign), sizeof(blockAlign));
    header.append(reinterpret_cast<const char *>(&bitsPerSample), sizeof(bitsPerSample));
    header.append("data");
    qint32 subchunk2Size = pcmData.size();
    header.append(reinterpret_cast<const char *>(&subchunk2Size), sizeof(subchunk2Size));

    file.write(header);
    file.write(pcmData);

    qDebug() << "WAV header and audio data written.";
}

}

TMyDevice::TMyDevice(QObject *parent)
    : QIODevice(parent)
{
}

void TMyDevice::startOpen(qint64 pointsCount, bool drawChart, QLineSeries *series, bool saveToFile,
                          QString filename)
{
    m_range = pointsCount;
    m_drawChart = drawChart;
    m_series = series;

    m_saveToFile = saveToFile;
    m_fileName = filename;

    QIODevice::open(QIODevice::WriteOnly);

    if (saveToFile && !filename.trimmed().isEmpty()) {
        m_file.setFileName(filename);
        if (!m_file.open(QIODevice::WriteOnly))
            qWarning() << "TMyDevice: could not open raw output file" << filename;
    }
}

void TMyDevice::setCaptureFormat(const QAudioFormat &fmt)
{
    m_captureFormat = fmt;
}

void TMyDevice::setRawPcmSink(QIODevice *sink)
{
    m_rawPcmSink = sink;
}

void TMyDevice::resetForNewRecording()
{
    m_waveformWindow.clear();
}

void TMyDevice::closeEnd() {}

void TMyDevice::decodeToMonoInt16(const char *data, qint64 maxSize, std::vector<int16_t> &outMono)
{
    outMono.clear();
    if (!data || maxSize <= 0)
        return;

    const int ch = qMax(1, m_captureFormat.channelCount());
    const auto sf = m_captureFormat.sampleFormat();

    if (sf == QAudioFormat::Int16) {
        const size_t frameBytes = static_cast<size_t>(ch) * sizeof(int16_t);
        if (static_cast<qint64>(frameBytes) > maxSize)
            return;
        const int nFrames = static_cast<int>(maxSize / static_cast<qint64>(frameBytes));
        const int16_t *base = reinterpret_cast<const int16_t *>(data);
        outMono.reserve(static_cast<size_t>(nFrames));
        for (int i = 0; i < nFrames; ++i) {
            int32_t acc = 0;
            for (int c = 0; c < ch; ++c)
                acc += static_cast<int32_t>(base[i * ch + c]);
            outMono.push_back(static_cast<int16_t>(acc / ch));
        }
        return;
    }

    if (sf == QAudioFormat::Int32) {
        const size_t frameBytes = static_cast<size_t>(ch) * sizeof(int32_t);
        if (static_cast<qint64>(frameBytes) > maxSize)
            return;
        const int nFrames = static_cast<int>(maxSize / static_cast<qint64>(frameBytes));
        const int32_t *base = reinterpret_cast<const int32_t *>(data);
        outMono.reserve(static_cast<size_t>(nFrames));
        for (int i = 0; i < nFrames; ++i) {
            int64_t acc = 0;
            for (int c = 0; c < ch; ++c)
                acc += static_cast<int64_t>(base[i * ch + c]);
            const double avg = static_cast<double>(acc) / static_cast<double>(ch);
            const double norm = avg / 2147483648.0;
            const double cl = std::clamp(norm, -1.0, 1.0);
            outMono.push_back(static_cast<int16_t>(cl * 32767.0));
        }
        return;
    }

    if (sf == QAudioFormat::Float) {
        const size_t frameBytes = static_cast<size_t>(ch) * sizeof(float);
        if (static_cast<qint64>(frameBytes) > maxSize)
            return;
        const int nFrames = static_cast<int>(maxSize / static_cast<qint64>(frameBytes));
        const float *base = reinterpret_cast<const float *>(data);
        outMono.reserve(static_cast<size_t>(nFrames));
        for (int i = 0; i < nFrames; ++i) {
            float acc = 0.f;
            for (int c = 0; c < ch; ++c)
                acc += base[i * ch + c];
            acc /= static_cast<float>(ch);
            acc = std::clamp(acc, -1.0f, 1.0f);
            outMono.push_back(static_cast<int16_t>(acc * 32767.0f));
        }
        return;
    }

    if (sf == QAudioFormat::UInt8) {
        const size_t frameBytes = static_cast<size_t>(ch) * sizeof(quint8);
        if (static_cast<qint64>(frameBytes) > maxSize)
            return;
        const int nFrames = static_cast<int>(maxSize / static_cast<qint64>(frameBytes));
        const quint8 *base = reinterpret_cast<const quint8 *>(data);
        outMono.reserve(static_cast<size_t>(nFrames));
        for (int i = 0; i < nFrames; ++i) {
            int acc = 0;
            for (int c = 0; c < ch; ++c) {
                const int u = static_cast<int>(base[i * ch + c]) - 128;
                acc += u;
            }
            const int avg = acc / ch;
            outMono.push_back(static_cast<int16_t>(std::clamp(avg * 256, -32768, 32767)));
        }
    }
}

qint64 TMyDevice::readData(char *data, qint64 maxSize)
{
    Q_UNUSED(data)
    Q_UNUSED(maxSize)
    return -1;
}

qint64 TMyDevice::writeData(const char *data, qint64 maxSize)
{
    if (m_rawPcmSink && m_rawPcmSink->isOpen()) {
        const qint64 w = m_rawPcmSink->write(data, maxSize);
        if (w != maxSize)
            qWarning() << "TMyDevice: raw PCM write" << w << "of" << maxSize << "bytes";
    }

    std::vector<int16_t> samplesVec;
    decodeToMonoInt16(data, maxSize, samplesVec);
    if (samplesVec.empty())
        return maxSize;

    QByteArray monoPcm16;
    monoPcm16.resize(static_cast<int>(samplesVec.size() * sizeof(int16_t)));
    std::memcpy(monoPcm16.data(), samplesVec.data(), monoPcm16.size());
    emit monoPcm16Ready(monoPcm16, qMax(1, m_captureFormat.sampleRate()));

    if (m_drawChart && m_series) {
        const int numNewSamples = static_cast<int>(samplesVec.size());
        QList<QPointF> points;
        points.reserve(static_cast<int>(m_range));
        const int oldCount = m_waveformWindow.size();

        if (oldCount < m_range)
            points = m_waveformWindow;
        else {
            for (int i = numNewSamples; i < oldCount; ++i)
                points.append(QPointF(i - numNewSamples, m_waveformWindow.at(i).y()));
        }

        const int curCount = points.size();
        for (int i = 0; i < numNewSamples; ++i)
            points.append(QPointF(curCount + i, samplesVec[static_cast<size_t>(i)]));

        m_waveformWindow = points;
        emit waveformPointsReady(points);
    }

    return maxSize;
}

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindow)
{
    ui->setupUi(this);

    if (ui->plainTextEdit_appLog) {
        QFont logFont = ui->plainTextEdit_appLog->font();
        logFont.setStyleHint(QFont::Monospace);
        ui->plainTextEdit_appLog->setFont(logFont);
        ui->plainTextEdit_appLog->document()->setMaximumBlockCount(2500);
        ui->plainTextEdit_appLog->setStyleSheet(
            QStringLiteral("QPlainTextEdit#plainTextEdit_appLog {"
                           "  color: #6d7373;"
                           "  background: transparent;"
                           "  border: none;"
                           "}"));
        QPalette logPal = ui->plainTextEdit_appLog->palette();
        logPal.setColor(QPalette::PlaceholderText, QColor(QStringLiteral("#4a4e4e")));
        ui->plainTextEdit_appLog->setPalette(logPal);
    }
    initializeQtLogFileConfig();
    s_prevQtMsgHandler = qInstallMessageHandler(mainWindowQtMessageHandler);
    s_mainWindowForQtLog = this;
    appendDebugLogLine(QStringLiteral("Initiate client application.."));

#if defined(USE_LOCAL_RVC)
    const QString res = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("Modules"));
    m_localRvc = std::make_unique<localrvc::RvcLocalOnnxBackend>(
        std::filesystem::path(res.toStdWString()));
    if (ui->comboBox && m_localRvc) {
        auto applyOrtBackendCombo = [this](int idx) {
            if (!m_localRvc)
                return;
            using Dev = localrvc::RvcLocalOnnxBackend::ExecutionDevice;
            Dev d = Dev::Auto;
            if (idx == 1)
                d = Dev::CpuOnly;
            else if (idx == 2)
                d = Dev::GpuPreferred;
            m_localRvc->setExecutionDevice(d);
            if (idx == 2) {
                appendDebugLogLine(QStringLiteral("GPU cuda success."));
            } else if (idx == 1) {
                appendDebugLogLine(QStringLiteral("CPU mode selected."));
            } else {
                appendDebugLogLine(QStringLiteral("Auto backend selected (GPU/CPU)."));
            }
        };
        connect(ui->comboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this, applyOrtBackendCombo);
        applyOrtBackendCombo(ui->comboBox->currentIndex());
    }
#endif

    setFixedSize(700, 525);

    if (ui->mainSplitter) {
        ui->mainSplitter->setHandleWidth(0);
        ui->mainSplitter->setChildrenCollapsible(false);
        ui->mainSplitter->setSizes({245, 455});
        if (QSplitterHandle *h = ui->mainSplitter->handle(1)) {
            h->setEnabled(false);
        }
    }

    if (ui->rightSplitter) {
        ui->rightSplitter->setHandleWidth(0);
        ui->rightSplitter->setChildrenCollapsible(false);
        ui->rightSplitter->setStretchFactor(0, 0);
        ui->rightSplitter->setStretchFactor(1, 1);
        ui->rightSplitter->setSizes({1, 1000});
        if (QSplitterHandle *h = ui->rightSplitter->handle(1)) {
            h->setEnabled(false);
        }
    }

    m_mediaDevices = new QMediaDevices(this);

    initChart();
    m_myDevice = new TMyDevice(this);
    QString fileName = QStringLiteral("Hello");
    bool saveToFile = false;
    bool drawChart = true;
    m_myDevice->startOpen(m_bufferSize, drawChart, m_lineSeries, saveToFile, fileName);
    connect(m_myDevice, &TMyDevice::waveformPointsReady, this, &MainWindow::applyWaveformPoints,
            Qt::QueuedConnection);
    connect(m_myDevice, &TMyDevice::monoPcm16Ready, this, &MainWindow::onRealtimePcm16Ready,
            Qt::QueuedConnection);
    setupAudioInputUi();
    refreshModelCombo();
    if (ui->spinBox_liveSemitone) {
        m_rtPitchSemitones.store(static_cast<int64_t>(ui->spinBox_liveSemitone->value()));
        connect(ui->spinBox_liveSemitone, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int v) {
            m_rtPitchSemitones.store(static_cast<int64_t>(v));
            qDebug() << "[RT] semitone set to" << v;
        });
    }
    if (ui->buttonBeginEnd) {
        connect(ui->buttonBeginEnd, &QPushButton::clicked, this, &MainWindow::onStartClicked);
    }
    if (ui->comboBox_captureMode) {
        connect(ui->comboBox_captureMode, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                &MainWindow::onCaptureModeChanged);
    }
    if (ui->buttonPlayback) {
        connect(ui->buttonPlayback, &QPushButton::clicked, this, &MainWindow::onStopClicked);
    }
    updatePlayerControlsForMode();

    setupAudioOutputUi();

    m_rtDrainTimer = new QTimer(this);
    m_rtDrainTimer->setInterval(10);
    connect(m_rtDrainTimer, &QTimer::timeout, this, [this]() { drainRealtimeOutput(); });
}

MainWindow::~MainWindow()
{
    if (s_mainWindowForQtLog == this) {
        qInstallMessageHandler(s_prevQtMsgHandler);
        s_prevQtMsgHandler = nullptr;
        s_mainWindowForQtLog = nullptr;
    }
    teardownRealtimeOutput();
    if (m_audioSource) {
        m_audioSource->stop();
        delete m_audioSource;
        m_audioSource = nullptr;
    }
    if (m_myDevice)
        m_myDevice->setRawPcmSink(nullptr);
    if (m_recordPcmFile.isOpen())
        m_recordPcmFile.close();
    if (m_myDevice)
        m_myDevice->closeEnd();
    delete ui;
}

void MainWindow::showEvent(QShowEvent *event)
{
    QMainWindow::showEvent(event);
    updatePlayerControlsForMode();
}

void MainWindow::appendDebugLogLine(const QString &line)
{
    if (!ui || !ui->plainTextEdit_appLog) {
        return;
    }
    const QString timestamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    ui->plainTextEdit_appLog->appendPlainText(QStringLiteral("[%1] %2").arg(timestamp, line));
    QTextCursor cursor(ui->plainTextEdit_appLog->document());
    cursor.movePosition(QTextCursor::End);
    ui->plainTextEdit_appLog->setTextCursor(cursor);
}

void MainWindow::setupAudioInputUi()
{
    if (!ui->comboBox_inputDevice) {
        return;
    }

    refreshInputDeviceCombo();
    connect(ui->comboBox_inputDevice, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &MainWindow::onAudioInputDeviceChanged);
    if (m_mediaDevices) {
        connect(m_mediaDevices, &QMediaDevices::audioInputsChanged, this,
                &MainWindow::refreshInputDeviceCombo);
    }
}

void MainWindow::refreshInputDeviceCombo()
{
    if (!ui->comboBox_inputDevice) {
        return;
    }

    const QSignalBlocker blocker(ui->comboBox_inputDevice);
    ui->comboBox_inputDevice->clear();
    ui->comboBox_inputDevice->addItem(tr("Default"), QVariant(QString()));

    const QList<QAudioDevice> ins = QMediaDevices::audioInputs();
    const QAudioDevice sysDefault = QMediaDevices::defaultAudioInput();
    int defaultIdx = 0;
    int row = 1;
    for (const QAudioDevice &device : ins) {
        ui->comboBox_inputDevice->addItem(device.description(), QVariant::fromValue(device));
        if (!sysDefault.isNull() && device.id() == sysDefault.id())
            defaultIdx = row;
        ++row;
    }

    if (ins.isEmpty()) {
        ui->comboBox_inputDevice->setEnabled(false);
        ui->comboBox_inputDevice->setCurrentIndex(0);
    } else {
        ui->comboBox_inputDevice->setEnabled(true);
        ui->comboBox_inputDevice->setCurrentIndex(defaultIdx);
    }

    if (m_myDevice)
        recreateAudioSource();
}

void MainWindow::onAudioInputDeviceChanged(int)
{
    recreateAudioSource();
}

void MainWindow::setupAudioOutputUi()
{
    if (!ui->comboBox_outputDevice) {
        return;
    }

    refreshOutputDeviceCombo();
    connect(ui->comboBox_outputDevice, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &MainWindow::onOutputDeviceComboChanged);
    if (m_mediaDevices) {
        connect(m_mediaDevices, &QMediaDevices::audioOutputsChanged, this,
                &MainWindow::refreshOutputDeviceCombo);
    }
}

void MainWindow::refreshOutputDeviceCombo()
{
    if (!ui->comboBox_outputDevice) {
        return;
    }

    const QSignalBlocker blocker(ui->comboBox_outputDevice);
    ui->comboBox_outputDevice->clear();

    const QList<QAudioDevice> outs = QMediaDevices::audioOutputs();
    if (outs.isEmpty()) {
        ui->comboBox_outputDevice->addItem(tr("No audio outputs found"));
        ui->comboBox_outputDevice->setEnabled(false);
        return;
    }

    ui->comboBox_outputDevice->setEnabled(true);
    const QAudioDevice def = QMediaDevices::defaultAudioOutput();
    int defaultIdx = 0;
    for (int i = 0; i < outs.size(); ++i) {
        ui->comboBox_outputDevice->addItem(outs.at(i).description(), QVariant::fromValue(outs.at(i)));
        if (outs.at(i).id() == def.id()) {
            defaultIdx = i;
        }
    }
    ui->comboBox_outputDevice->setCurrentIndex(defaultIdx);
    applySelectedAudioOutputDevice();
}

void MainWindow::applySelectedAudioOutputDevice()
{
    if (m_isRecording && isRealtimeModeCombo(ui->comboBox_captureMode))
        setupRealtimeOutput();
}

void MainWindow::onOutputDeviceComboChanged(int)
{
    applySelectedAudioOutputDevice();
    if (m_isRecording && isRealtimeModeCombo(ui->comboBox_captureMode))
        setupRealtimeOutput();
}

void MainWindow::initChart()
{
    chart = new QChart;
    const QColor bg(2, 2, 3);
    chart->setBackgroundBrush(QBrush(bg));
    chart->setMargins(QMargins(0, 0, 0, 0));
  

    m_lineSeries = new QLineSeries;
    chart->addSeries(m_lineSeries);
    m_lineSeries->setUseOpenGL(false);
    m_lineSeries->setColor(QColor(52, 103, 146));

    auto *axisX = new QValueAxis;
    axisX->setRange(0, m_bufferSize);
    auto *axisY = new QValueAxis;
    axisY->setRange(-32768, 32767);
    axisX->hide();
    axisY->hide();

    chart->addAxis(axisX, Qt::AlignBottom);
    chart->addAxis(axisY, Qt::AlignLeft);
    m_lineSeries->attachAxis(axisX);
    m_lineSeries->attachAxis(axisY);

    chart->legend()->hide();

    auto *chartView = new QChartView(chart);
    chartView->setRenderHint(QPainter::Antialiasing);

    if (ui->my_verticalLayout_2)
        ui->my_verticalLayout_2->addWidget(chartView);
}

void MainWindow::recreateAudioSource(int preferredInputSampleRateHz)
{
    if (m_myDevice == nullptr)
        return;

    if (m_audioSource) {
        const bool wasRecording = (m_audioSource->state() == QAudio::ActiveState);
        if (wasRecording)
            m_audioSource->stop();
        delete m_audioSource;
        m_audioSource = nullptr;
        if (wasRecording) {
            if (m_myDevice)
                m_myDevice->setRawPcmSink(nullptr);
            if (m_recordPcmFile.isOpen())
                m_recordPcmFile.close();
            m_isRecording = false;
            m_hasCompletedRecording = false;
            updatePlayerControlsForMode();
        }
    }

    QAudioDevice inputDevice = QMediaDevices::defaultAudioInput();
    if (ui->comboBox_inputDevice) {
        const int devIdx = ui->comboBox_inputDevice->currentIndex();
        if (devIdx > 0) {
            const QVariant v = ui->comboBox_inputDevice->itemData(devIdx);
            if (v.canConvert<QAudioDevice>()) {
                const QAudioDevice chosen = v.value<QAudioDevice>();
                if (!chosen.isNull())
                    inputDevice = chosen;
            }
        }
    }

    if (inputDevice.isNull()) {
        qWarning() << "recreateAudioSource: no audio input device";
        m_inputFormat = {};
        return;
    }

    const QAudioFormat format = pickCaptureFormatWithPreference(inputDevice, preferredInputSampleRateHz);

    m_inputFormat = format;
    m_myDevice->setCaptureFormat(format);
    m_audioSource = new QAudioSource(inputDevice, format, this);
    m_audioSource->setVolume(1.0f);
}

void MainWindow::applyWaveformPoints(const QList<QPointF> &points)
{
    if (m_lineSeries)
        m_lineSeries->replace(points);
}

void MainWindow::updatePlayerControlsForMode()
{
    const bool realtimeMode = isRealtimeModeCombo(ui->comboBox_captureMode);
    if (ui->buttonBeginEnd)
        ui->buttonBeginEnd->setText(realtimeMode ? tr("Start Live") : tr("Start Record"));
    if (ui->buttonPlayback)
        ui->buttonPlayback->setText(tr("Stop"));
    if (ui->buttonSaveRecording)
        ui->buttonSaveRecording->setText(tr("..."));
    if (ui->buttonBeginEnd)
        ui->buttonBeginEnd->setEnabled(!m_isRecording);
    if (ui->buttonPlayback)
        ui->buttonPlayback->setEnabled(m_isRecording);
    if (ui->buttonSaveRecording)
        ui->buttonSaveRecording->setEnabled(m_hasCompletedRecording);
}

void MainWindow::onCaptureModeChanged(int)
{
    if (m_isRecording) {
        if (isRealtimeModeCombo(ui->comboBox_captureMode))
            setupRealtimeOutput();
        else
            teardownRealtimeOutput();
    }
    updatePlayerControlsForMode();
}

void MainWindow::refreshModelCombo()
{
    if (!ui->comboBox_modelSelect)
        return;
    const QSignalBlocker blocker(ui->comboBox_modelSelect);
    ui->comboBox_modelSelect->clear();

    const QString modelsDir = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("models"));
    QDir d(modelsDir);
    const QStringList files = d.entryList(QStringList() << "*.onnx" << "*.ONNX", QDir::Files, QDir::Name);
    for (const QString &f : files)
        ui->comboBox_modelSelect->addItem(f, d.absoluteFilePath(f));
    if (files.isEmpty())
        ui->comboBox_modelSelect->addItem(tr("No models in ./models"), QVariant(QString()));
}

QString MainWindow::selectedModelPath() const
{
    if (!ui->comboBox_modelSelect)
        return {};
    const QString p = ui->comboBox_modelSelect->currentData().toString();
    return QDir::cleanPath(p);
}

void MainWindow::setupRealtimeOutput()
{
    teardownRealtimeOutput();
    QAudioDevice outDev = QMediaDevices::defaultAudioOutput();
    if (ui->comboBox_outputDevice && ui->comboBox_outputDevice->isEnabled()) {
        const QVariant v = ui->comboBox_outputDevice->currentData();
        if (v.isValid()) {
            const QAudioDevice sel = v.value<QAudioDevice>();
            if (!sel.isNull())
                outDev = sel;
        }
    }
    if (outDev.isNull()) {
        qWarning() << "[RT] no default output device";
        return;
    }

    qDebug() << "[RT] default output:" << outDev.description();
    qDebug() << "[RT] preferred output rate/ch/fmt:"
             << outDev.preferredFormat().sampleRate()
             << outDev.preferredFormat().channelCount()
             << static_cast<int>(outDev.preferredFormat().sampleFormat());

    QAudioFormat outFmt;
    bool found = false;
    const QList<int> rates = { 48000, 44100 };
    const QList<int> channels = { 1, 2 };
    const QList<QAudioFormat::SampleFormat> samples = { QAudioFormat::Int16, QAudioFormat::Float };
    for (int rate : rates) {
        for (int ch : channels) {
            for (auto sf : samples) {
                QAudioFormat cand;
                cand.setSampleRate(rate);
                cand.setChannelCount(ch);
                cand.setSampleFormat(sf);
                if (outDev.isFormatSupported(cand)) {
                    outFmt = cand;
                    found = true;
                    break;
                }
            }
            if (found)
                break;
        }
        if (found)
            break;
    }
    if (!found)
        outFmt = outDev.preferredFormat();
    if (!outDev.isFormatSupported(outFmt)) {
        qWarning() << "[RT] selected output format unsupported; disabling realtime output";
        return;
    }

    m_rtAudioSink = new QAudioSink(outDev, outFmt, this);
    m_rtOutputFormat = outFmt;
    m_rtPendingOut.clear();
    m_rtPendingOffset = 0;
    m_rtLastOutputSample = 0.0f;
    m_rtHasLastOutputSample = false;
    m_rtForceDeclickPrefix = false;
    connect(m_rtAudioSink, &QAudioSink::stateChanged, this, [this](QAudio::State st) {
        if (!m_rtAudioSink)
            return;
        qDebug() << "[RT] sink state/error:" << st << m_rtAudioSink->error();
        if (st == QAudio::IdleState || st == QAudio::ActiveState)
            drainRealtimeOutput();
    });
    const int bytesPerFrame = qMax(2, outFmt.bytesPerFrame());
    m_rtAudioSink->setBufferSize(qMax(8192, bytesPerFrame * (outFmt.sampleRate() / 20)));
    m_rtAudioOut = m_rtAudioSink->start();
    if (!m_rtAudioOut) {
        qWarning() << "[RT] sink start failed, null io device";
        delete m_rtAudioSink;
        m_rtAudioSink = nullptr;
        return;
    }
    qDebug() << "[RT] output ready rate/ch/fmt:" << outFmt.sampleRate() << outFmt.channelCount()
             << static_cast<int>(outFmt.sampleFormat())
             << "bufferBytes:" << m_rtAudioSink->bufferSize();
#if defined(USE_LOCAL_RVC)
    startRealtimeWorker();
#endif
    if (m_rtDrainTimer && !m_rtDrainTimer->isActive())
        m_rtDrainTimer->start();
}

void MainWindow::teardownRealtimeOutput()
{
#if defined(USE_LOCAL_RVC)
    stopRealtimeWorker();
#endif
    if (m_rtDrainTimer && m_rtDrainTimer->isActive())
        m_rtDrainTimer->stop();
    if (m_rtAudioSink) {
        m_rtAudioSink->stop();
        delete m_rtAudioSink;
        m_rtAudioSink = nullptr;
    }
    m_rtAudioOut = nullptr;
    m_rtOutputFormat = {};
    m_rtPendingOut.clear();
    m_rtPendingOffset = 0;
    m_rtLastOutputSample = 0.0f;
    m_rtHasLastOutputSample = false;
    m_rtForceDeclickPrefix = false;
}

#if defined(USE_LOCAL_RVC)
void MainWindow::startRealtimeWorker()
{
    stopRealtimeWorker();
    if (!m_localRvc)
        return;
    m_rtWorkerStop = false;
    m_rtWorkerRunning = true;
    m_rtWorker = std::thread([this]() { realtimeWorkerLoop(); });
    qDebug() << "[RT] worker started";
}

void MainWindow::stopRealtimeWorker()
{
    {
        std::lock_guard<std::mutex> lk(m_rtWorkerMutex);
        if (!m_rtWorkerRunning)
            return;
        m_rtWorkerStop = true;
    }
    m_rtWorkerCv.notify_all();
    if (m_rtWorker.joinable())
        m_rtWorker.join();
    {
        std::lock_guard<std::mutex> lk(m_rtWorkerMutex);
        m_rtWorkerRunning = false;
        m_rtWorkerStop = false;
        m_rtRequestBackendReset.store(false);
        m_rtInput48kQueue.clear();
        m_rtOutput48kQueue.clear();
    }
    qDebug() << "[RT] worker stopped";
}

void MainWindow::realtimeWorkerLoop()
{
    qDebug() << "[RT] worker loop enter";
    const size_t hop48k = m_localRvc->realtimeHopSamples48k();
    const size_t frame48k = m_localRvc->realtimeRequiredSamples48k();
    const size_t maxFeed48k = hop48k * 8;
    qDebug() << "[RT] pipeline-rate hop/frame/maxFeed:" << hop48k << frame48k << maxFeed48k;
    while (true) {
        std::vector<float> inChunk;
        {
            std::unique_lock<std::mutex> lk(m_rtWorkerMutex);
            m_rtWorkerCv.wait(lk, [this, hop48k] {
                return m_rtWorkerStop || m_rtInput48kQueue.size() >= hop48k;
            });
            if (m_rtWorkerStop && m_rtInput48kQueue.empty())
                break;
            const size_t avail = m_rtInput48kQueue.size();
            if (avail == 0) {
                if (m_rtWorkerStop)
                    break;
                continue;
            }
            const size_t take = m_rtWorkerStop ? avail : (std::min)(avail, maxFeed48k);
            inChunk.assign(m_rtInput48kQueue.begin(),
                           m_rtInput48kQueue.begin() + static_cast<std::ptrdiff_t>(take));
            m_rtInput48kQueue.erase(m_rtInput48kQueue.begin(),
                                    m_rtInput48kQueue.begin() + static_cast<std::ptrdiff_t>(take));
        }

        if (inChunk.empty())
            continue;

        if (m_rtRequestBackendReset.exchange(false)) {
            m_localRvc->resetRealtimeState();
            qWarning() << "[RT] backend realtime state reset after backlog recovery";
        }

        m_localRvc->setPitchSemitones(m_rtPitchSemitones.load());
        std::vector<float> out48k;
        std::string err;
        if (!m_localRvc->convertRealtime48k(inChunk, out48k, err)) {
            qWarning() << "[RT] worker convert failed:" << QString::fromStdString(err);
            continue;
        }
        if (!out48k.empty()) {
            std::lock_guard<std::mutex> lk(m_rtWorkerMutex);
            m_rtOutput48kQueue.insert(m_rtOutput48kQueue.end(), out48k.begin(), out48k.end());
        }
    }
    qDebug() << "[RT] worker loop exit";
}
#endif

void MainWindow::drainRealtimeOutput()
{
    if (!m_rtAudioSink || !m_rtAudioOut)
        return;
#if defined(USE_LOCAL_RVC)
    if (m_rtPendingOut.isEmpty()) {
        std::vector<float> pull48k;
        {
            std::lock_guard<std::mutex> lk(m_rtWorkerMutex);
            if (!m_rtOutput48kQueue.empty())
                pull48k.swap(m_rtOutput48kQueue);
        }
        if (!pull48k.empty()) {
            const int outRate = m_rtOutputFormat.sampleRate() > 0 ? m_rtOutputFormat.sampleRate() : 48000;
            int nativeHz = 48000;
#if defined(USE_LOCAL_RVC)
            if (m_localRvc)
                nativeHz = m_localRvc->pipelineNativeSampleRate();
#endif
            std::vector<float> toDevice = resampleLinear(pull48k, nativeHz, outRate);
            const bool edgeBlend = softenRealtimeOutput(toDevice, outRate, m_rtLastOutputSample, m_rtHasLastOutputSample);
            if (edgeBlend || m_rtForceDeclickPrefix) {
                rtLightDeclickPrefix(toDevice, outRate);
                m_rtForceDeclickPrefix = false;
            }
            const QByteArray outBytes = encodeForAudioFormat(toDevice, m_rtOutputFormat);
            if (!outBytes.isEmpty())
                m_rtPendingOut.append(outBytes);
        }
    }
#endif
    if (m_rtPendingOut.isEmpty())
        return;

    while (m_rtPendingOffset < m_rtPendingOut.size()) {
        const int remaining = m_rtPendingOut.size() - m_rtPendingOffset;
        const qint64 toWrite = static_cast<qint64>(remaining);
        const qint64 wrote = m_rtAudioOut->write(m_rtPendingOut.constData() + m_rtPendingOffset, toWrite);
        if (wrote <= 0)
            break;
        m_rtPendingOffset += static_cast<int>(wrote);
    }
    if (m_rtPendingOffset >= m_rtPendingOut.size()) {
        m_rtPendingOut.clear();
        m_rtPendingOffset = 0;
    } else {
        const int queued = m_rtPendingOut.size() - m_rtPendingOffset;
        const int hardCap = (std::max)(static_cast<int>(m_rtAudioSink->bufferSize() * 6), 96000);
        if (queued > hardCap) {
            const int drop = queued - hardCap;
            {
                std::lock_guard<std::mutex> lk(m_rtWorkerMutex);
                m_rtInput48kQueue.clear();
                m_rtOutput48kQueue.clear();
            }
            m_rtRequestBackendReset.store(true);
            m_rtWorkerCv.notify_one();

            m_rtPendingOut.clear();
            m_rtPendingOffset = 0;
            m_rtHasLastOutputSample = false;
            m_rtForceDeclickPrefix = true;
            qWarning() << "[RT] backlog recovery reset; dropped bytes:" << drop << "cap:" << hardCap;
            return;
        }
        if (queued > (m_rtAudioSink->bufferSize() * 4))
            qWarning() << "[RT] output backlog bytes:" << queued << "(possible latency/choppiness)";
    }
}

void MainWindow::onRealtimePcm16Ready(const QByteArray &monoPcm16, int inputSampleRate)
{
    if (!m_isRecording || !isRealtimeModeCombo(ui->comboBox_captureMode))
        return;
    if (!m_rtAudioOut || monoPcm16.isEmpty())
        return;
#if defined(USE_LOCAL_RVC)
    if (!m_localRvc)
        return;

    const std::vector<float> inFloat = pcm16ToFloat(monoPcm16);
    int targetNative = 48000;
#if defined(USE_LOCAL_RVC)
    if (m_localRvc)
        targetNative = m_localRvc->pipelineNativeSampleRate();
#endif
    const std::vector<float> inPipeline = resampleLinear(inFloat, inputSampleRate, targetNative);
    if (inPipeline.empty())
        return;

    {
        std::lock_guard<std::mutex> lk(m_rtWorkerMutex);
        m_rtInput48kQueue.insert(m_rtInput48kQueue.end(), inPipeline.begin(), inPipeline.end());
    }
    m_rtWorkerCv.notify_one();
    drainRealtimeOutput();
#else
    static bool sWarnedRtDisabled = false;
    if (!sWarnedRtDisabled) {
        sWarnedRtDisabled = true;
        qWarning() << "[RT] Local RVC backend is not compiled (USE_LOCAL_RVC off)."
                   << "Add Ext/onnxruntime (see CMake LOCAL_ONNX_DIR) so realtime conversion can run.";
    }
#endif
}

bool MainWindow::runOfflineRvcOnLastRecording()
{
#if !defined(USE_LOCAL_RVC)
    qWarning() << "[OFFLINE] Local RVC backend is not compiled (USE_LOCAL_RVC off)."
               << "Skipping ONNX conversion.";
    return false;
#else
    if (!m_localRvc || m_lastRecordedWavPath.isEmpty() || !QFile::exists(m_lastRecordedWavPath))
        return false;
    const QString modelPath = selectedModelPath();
    if (modelPath.isEmpty() || !QFile::exists(modelPath)) {
        qWarning() << "Local RVC: selected model missing in ./models";
        return false;
    }
    m_localRvc->setVoiceOnnxPath(std::filesystem::path(modelPath.toStdWString()));
    m_localRvc->setPitchSemitones(m_rtPitchSemitones.load());
    std::string err;
    const QString outPath = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("temp_rvc.wav"));
    if (!m_localRvc->convertRecordingWavToRvcWav(std::filesystem::path(m_lastRecordedWavPath.toStdWString()),
                                                 std::filesystem::path(outPath.toStdWString()), err)) {
        qWarning() << "Local RVC failed:" << QString::fromStdString(err);
        return false;
    }
    qDebug() << "Local RVC wrote" << outPath;
    return true;
#endif
}

void MainWindow::onStartClicked()
{
    if (!ui->buttonBeginEnd || !m_myDevice || m_isRecording)
        return;

    int preferCaptureHz = 0;
#if defined(USE_LOCAL_RVC)
    if (isRealtimeModeCombo(ui->comboBox_captureMode) && m_localRvc) {
        const QString modelPath = selectedModelPath();
        if (!modelPath.isEmpty() && QFile::exists(modelPath))
            m_localRvc->setVoiceOnnxPath(std::filesystem::path(modelPath.toStdWString()));
        else
            qWarning() << "[RT] no valid model selected in ./models:" << modelPath;
        std::string loadErr;
        if (!m_localRvc->ensureLoaded(loadErr)) {
            qWarning() << "[RT] ensureLoaded failed:" << QString::fromStdString(loadErr);
            return;
        }
        m_localRvc->resetRealtimeState();
        preferCaptureHz = m_localRvc->pipelineNativeSampleRate();
        qDebug() << "[RT] backend preloaded; capture target Hz:" << preferCaptureHz;
    }
#endif

    recreateAudioSource(preferCaptureHz);
    if (!m_audioSource) {
        qWarning() << "onStartClicked: no audio source (no input device?)";
        return;
    }

    const QString exeDir = QCoreApplication::applicationDirPath();
    const QString rawPath = exeDir + QDir::separator() + QStringLiteral("temp_capture.pcm");
    m_recordPcmFile.setFileName(rawPath);
    if (!m_recordPcmFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        qWarning() << "onStartClicked: cannot open raw PCM file" << rawPath;
        return;
    }

    m_myDevice->setRawPcmSink(&m_recordPcmFile);
    m_myDevice->resetForNewRecording();
    m_lineSeries->clear();

    qDebug() << "Recording now... format:" << m_inputFormat.sampleRate() << "Hz"
             << "ch" << m_inputFormat.channelCount()
             << "fmt" << static_cast<int>(m_inputFormat.sampleFormat());

    if (isRealtimeModeCombo(ui->comboBox_captureMode)) {
#if !defined(USE_LOCAL_RVC)
        qWarning() << "[RT] capture will start, but Local RVC is disabled at build time."
                   << "This run will NOT convert voice.";
#endif
        setupRealtimeOutput();
    }

    m_audioSource->start(m_myDevice);
    if (m_audioSource->error() != QAudio::NoError) {
        qWarning() << "QAudioSource error:" << m_audioSource->error();
        if (isRealtimeModeCombo(ui->comboBox_captureMode))
            teardownRealtimeOutput();
        m_myDevice->setRawPcmSink(nullptr);
        m_recordPcmFile.close();
        return;
    }
    if (m_audioSource->state() != QAudio::ActiveState)
        qWarning() << "QAudioSource state after start:" << m_audioSource->state()
                   << "(expected Active)";

    m_isRecording = true;
    m_hasCompletedRecording = false;
    updatePlayerControlsForMode();
}

bool MainWindow::finalizeRecordingToWav(const QString &rawPcmPath, const QString &wavOutPath)
{
    QFile raw(rawPcmPath);
    if (!raw.open(QIODevice::ReadOnly)) {
        qWarning() << "finalizeRecordingToWav: cannot open raw PCM" << rawPcmPath;
        return false;
    }
    const QByteArray pcmData = raw.readAll();
    raw.close();

    if (pcmData.isEmpty()) {
        qWarning() << "finalizeRecordingToWav: no PCM captured";
        QFile::remove(rawPcmPath);
        return false;
    }

    QFile out(wavOutPath);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        qWarning() << "finalizeRecordingToWav: cannot write" << wavOutPath;
        return false;
    }
    const qint64 dataSize = pcmData.size();
    writeWavHeader(out, m_inputFormat, dataSize, pcmData);
    out.close();

    QFile::remove(rawPcmPath);
    qDebug() << "Wrote temp.wav from raw PCM bytes:" << pcmData.size()
             << "rate" << m_inputFormat.sampleRate() << "ch" << m_inputFormat.channelCount();
    return true;
}

void MainWindow::onStopClicked()
{
    if (!m_isRecording)
        return;

    if (m_audioSource)
        m_audioSource->stop();
    teardownRealtimeOutput();

    m_myDevice->setRawPcmSink(nullptr);
    m_recordPcmFile.close();

    const QString exeDir = QCoreApplication::applicationDirPath();
    const QString rawPath = exeDir + QDir::separator() + QStringLiteral("temp_capture.pcm");
    const QString wavPath = exeDir + QDir::separator() + QStringLiteral("temp.wav");
    m_lastRecordedWavPath = wavPath;

    const bool finalized = finalizeRecordingToWav(rawPath, wavPath);
    if (!finalized)
        qWarning() << "onStopClicked: could not build temp.wav (no data, bad format, or write error)";
    m_hasCompletedRecording = finalized;
    if (finalized && !isRealtimeModeCombo(ui->comboBox_captureMode))
        runOfflineRvcOnLastRecording();

    m_isRecording = false;
    updatePlayerControlsForMode();

}
