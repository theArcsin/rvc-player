#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QAudioFormat>
#include <QFile>
#include <QIODevice>
#include <QList>
#include <QMainWindow>
#include <QPointF>
#include <QShowEvent>
#include <QVector>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

#include <QtCharts/QChartGlobal>
#include <QtCharts/QChart>
#include <QtCharts/QLineSeries>

#include <vector>

namespace Ui {
class MainWindow;
}

class QAudioSink;
class QAudioSource;
class QMediaDevices;
class QTimer;

#if defined(USE_LOCAL_RVC)
namespace localrvc {
class RvcLocalOnnxBackend;
}
#endif

class TMyDevice : public QIODevice
{
    Q_OBJECT
private:
    qint64 m_range = 4000;

    QLineSeries *m_series = nullptr;

    bool m_saveToFile = false;
    QString m_fileName;
    QFile m_file;

    QIODevice *m_rawPcmSink = nullptr;

    QAudioFormat m_captureFormat{};
    QList<QPointF> m_waveformWindow;

    void decodeToMonoInt16(const char *data, qint64 maxSize, std::vector<int16_t> &outMono);

public:
    explicit TMyDevice(QObject *parent = nullptr);

    void startOpen(qint64 pointsCount, bool drawChart, QLineSeries *series, bool saveToFile,
                   QString filename);
    void closeEnd();

    void setCaptureFormat(const QAudioFormat &fmt);
    void setRawPcmSink(QIODevice *sink);
    void resetForNewRecording();

    bool m_drawChart = true;

protected:
    qint64 readData(char *data, qint64 maxSize) override;
    qint64 writeData(const char *data, qint64 maxSize) override;

signals:
    void updateBlockSize(qint64 blockSize);
    void waveformPointsReady(const QList<QPointF> &points);
    void monoPcm16Ready(const QByteArray &monoPcm16, int inputSampleRate);
};

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow();

protected:
    void showEvent(QShowEvent *event) override;

private:
    void setupAudioInputUi();
    void setupAudioOutputUi();
    void refreshInputDeviceCombo();
    void refreshOutputDeviceCombo();
    void applySelectedAudioOutputDevice();

    void initChart();
    void recreateAudioSource(int preferredInputSampleRateHz = 0);
    bool finalizeRecordingToWav(const QString &rawPcmPath, const QString &wavOutPath);
    void updatePlayerControlsForMode();
    void refreshModelCombo();
    QString selectedModelPath() const;
    void setupRealtimeOutput();
    void teardownRealtimeOutput();
    void drainRealtimeOutput();
#if defined(USE_LOCAL_RVC)
    void startRealtimeWorker();
    void stopRealtimeWorker();
    void realtimeWorkerLoop();
#endif
    void onRealtimePcm16Ready(const QByteArray &monoPcm16, int inputSampleRate);
    bool runOfflineRvcOnLastRecording();

private slots:
    void onOutputDeviceComboChanged(int index);
    void onAudioInputDeviceChanged(int index);
    void applyWaveformPoints(const QList<QPointF> &points);
    void onStartClicked();
    void onStopClicked();
    void onCaptureModeChanged(int index);
    void appendDebugLogLine(const QString &line);

private:
    Ui::MainWindow *ui;
    QMediaDevices *m_mediaDevices = nullptr;

    QAudioSource *m_audioSource = nullptr;
    TMyDevice *m_myDevice = nullptr;

    const qint64 m_bufferSize = 10000;
    QLineSeries *m_lineSeries = nullptr;
    QChart *chart = nullptr;

    QAudioFormat m_inputFormat{};
    QFile m_recordPcmFile;
    bool m_isRecording = false;
    bool m_hasCompletedRecording = false;
    QString m_lastRecordedWavPath;

#if defined(USE_LOCAL_RVC)
    std::unique_ptr<localrvc::RvcLocalOnnxBackend> m_localRvc;
    std::thread m_rtWorker;
    std::mutex m_rtWorkerMutex;
    std::condition_variable m_rtWorkerCv;
    std::vector<float> m_rtInput48kQueue;
    std::vector<float> m_rtOutput48kQueue;
    bool m_rtWorkerRunning = false;
    bool m_rtWorkerStop = false;
    std::atomic<bool> m_rtRequestBackendReset{false};
#endif
    QAudioSink *m_rtAudioSink = nullptr;
    QIODevice *m_rtAudioOut = nullptr;
    QAudioFormat m_rtOutputFormat{};
    QByteArray m_rtPendingOut;
    int m_rtPendingOffset = 0;
    QTimer *m_rtDrainTimer = nullptr;
    std::atomic<int64_t> m_rtPitchSemitones{0};
    float m_rtLastOutputSample = 0.0f;
    bool m_rtHasLastOutputSample = false;
    bool m_rtForceDeclickPrefix = false;
};

#endif
