#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#ifndef LOCAL_RVC_DEFAULT_VOICE_ONNX
#define LOCAL_RVC_DEFAULT_VOICE_ONNX L""
#endif

namespace localrvc {

class RvcLocalOnnxBackend {
public:
    enum class ExecutionDevice : int8_t { Auto = 0, CpuOnly = 1, GpuPreferred = 2 };

    explicit RvcLocalOnnxBackend(std::filesystem::path resourceDir);

    RvcLocalOnnxBackend(const RvcLocalOnnxBackend&) = delete;
    RvcLocalOnnxBackend& operator=(const RvcLocalOnnxBackend&) = delete;

    ~RvcLocalOnnxBackend();

    void setVoiceOnnxPath(const std::filesystem::path& onnxPath);
    void setPitchSemitones(int64_t semitones) { pitchShift_ = semitones; }

    void setExecutionDevice(ExecutionDevice device);
    ExecutionDevice executionDevice() const noexcept { return executionDevice_; }

    bool ensureLoaded(std::string& err);

    int pipelineNativeSampleRate() const noexcept { return pipelineNativeSampleRate_; }

    bool convertRecordingWavToRvcWav(const std::filesystem::path& inWav, const std::filesystem::path& outWav,
        std::string& err);
    bool convertRealtime48k(const std::vector<float>& in48kMono, std::vector<float>& out48kMono, std::string& err);
    void resetRealtimeState();

    size_t realtimeHopSamples48k() const;
    size_t realtimeRequiredSamples48k() const;

private:
    std::filesystem::path resourceDir_;
    std::filesystem::path voiceOnnxPath_;
    int64_t pitchShift_ = 0;
    ExecutionDevice executionDevice_ = ExecutionDevice::Auto;
    int pipelineNativeSampleRate_ = 48000;
    bool voiceReady_ = false;
};

}
