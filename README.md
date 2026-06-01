# LocalRVC

Desktop real-time voice conversion using ONNX Runtime and RVC based models. Capture from a microphone, run inference locally (CPU or GPU), and hear converted audio on your chosen output device or on a locally saved file.

![LocalRVC screenshot](NativeUI.png)


https://github.com/user-attachments/assets/f4033ad3-db09-4900-b5cb-42ca55547f70


## Features

- **Live** : Capture audio from the selected input device, convert through your RVC model in real time, and play the result on the selected output device (with waveform monitor).
- **Record** : Record microphone input, then run offline conversion; output is written next to the executable as `temp_rvc.wav` (raw capture as `temp.wav`).
- **Model selection** : a voice ONNX from the `rvc_models` folder in the UI.
- **Processing backend** : Auto, CPU-only, or GPU-preferred (CUDA).
- **Pitch** : Adjust semitones (−24 … +24) 

## Requirements

| Component | Notes |
|-----------|--------|
| **OS** | Windows (primary target; post-build steps copy DLLs beside the exe) |
| **Qt** | 6.x with Widgets, Multimedia, and Charts |
| **Compiler** | MSVC 2022 (64-bit) recommended |
| **CMake** | 3.16+ |
| **ONNX Runtime** | Prebuilt **1.25.0** with `include/` and `lib/` (see below) |
| **GPU (optional)** | Matching CUDA, cuDNN, and optionally TensorRT runtimes if you use the CUDA/TensorRT execution providers |


## Building

- Create `External` folder at the project root and add dependencies that match the versions in `CMakeLists.txt` 

## Adding voice models
- Voice models are not included in this repository. Export them from the RVC ecosystem as ONNX.
- Clone [RVC-Project/Retrieval-based-Voice-Conversion-WebUI](https://github.com/RVC-Project/Retrieval-based-Voice-Conversion-WebUI)
- Follow their install and training docs.
- Export using ONNX export tooling. `tools/export_onnx.py` (replace the original with [modified export_onnx](export_onnx.py))
- Copy the resulting .onnx into rvc_models/ next to LocalRVC.exe.
