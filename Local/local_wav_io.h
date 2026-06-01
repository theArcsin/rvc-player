#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace localrvc {

struct WavPcmSpec {
    int sampleRate = 0;
    int numChannels = 0;
    int bitsPerSample = 0;
    bool isFloat = false;
};


bool readWavMonoFloat(const std::string& path, int targetRate, std::vector<float>& outMono, WavPcmSpec* specOut,
    std::string& err);

bool writeWavMonoFloat(const std::string& path, const std::vector<float>& mono, int wavSampleRateHz, std::string& err);

bool writeWavMonoFloat48k(const std::string& path, const std::vector<float>& mono, std::string& err);

}
