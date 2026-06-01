#pragma once

#include <cstddef>
#include <vector>

namespace localrvc {

void extendComplexWave(std::vector<float>& audio, size_t samples, size_t refSamples);

}
