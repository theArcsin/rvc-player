#include "local_onnx_backend.h"

namespace localrvc {

namespace {

RvcLocalOnnxBackend::RvcLocalOnnxBackend(std::filesystem::path resourceDir)
    : resourceDir_(std::move(resourceDir))
{
}

RvcLocalOnnxBackend::~RvcLocalOnnxBackend() = default;

void RvcLocalOnnxBackend::setVoiceOnnxPath(const std::filesystem::path& onnxPath)
{
    voiceOnnxPath_ = onnxPath;
    voiceReady_ = false;
}

void RvcLocalOnnxBackend::setExecutionDevice(ExecutionDevice device)
{
    executionDevice_ = device;
}

bool RvcLocalOnnxBackend::ensureLoaded(std::string& err)
{
    (void)resourceDir_;
    (void)voiceOnnxPath_;
    (void)executionDevice_;

    voiceReady_ = false;
    return false;
}

bool RvcLocalOnnxBackend::convertRecordingWavToRvcWav(const std::filesystem::path& inWav,
    const std::filesystem::path& outWav, std::string& err)
{
    (void)inWav;
    (void)outWav;
    return false;
}

bool RvcLocalOnnxBackend::convertRealtime48k(const std::vector<float>& in48kMono,
    std::vector<float>& out48kMono, std::string& err)
{
    (void)in48kMono;
    out48kMono.clear();
    return false;
}

void RvcLocalOnnxBackend::resetRealtimeState()
{
}

size_t RvcLocalOnnxBackend::realtimeHopSamples48k() const
{
    return 8000;
}

size_t RvcLocalOnnxBackend::realtimeRequiredSamples48k() const
{
    return realtimeHopSamples48k() + 32000;
}

}
