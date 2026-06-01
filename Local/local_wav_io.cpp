#include "local_wav_io.h"

namespace localrvc {

bool readWavMonoFloat(const std::string& path, int targetRate, std::vector<float>& outMono, WavPcmSpec* specOut,
    std::string& err)
{
    (void)path;
    (void)targetRate;
    (void)specOut;
    outMono.clear();
    err = "local_wav_io::readWavMonoFloat is not implemented in this open-source build.";
    return false;
}

bool writeWavMonoFloat(const std::string& path, const std::vector<float>& mono, int wavSampleRateHz, std::string& err)
{
    (void)path;
    (void)mono;
    (void)wavSampleRateHz;
    err = "local_wav_io::writeWavMonoFloat is not implemented in this open-source build.";
    return false;
}

bool writeWavMonoFloat48k(const std::string& path, const std::vector<float>& mono, std::string& err)
{
    return writeWavMonoFloat(path, mono, 48000, err);
}

}
