cmake_minimum_required(VERSION 3.16)

project(LocalRVC VERSION 0.1 LANGUAGES CXX)

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets Multimedia Charts)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets Multimedia Charts)

set(LOCAL_RVC_DIR "${PROJECT_SOURCE_DIR}/Local")
set(LOCAL_ONNX_DIR "${PROJECT_SOURCE_DIR}/External/onnxruntime/v1.25.0" CACHE PATH
    "ONNX Runtime root directory (v1.25.0); must contain include/ and lib/")
if(NOT EXISTS "${LOCAL_ONNX_DIR}/lib/onnxruntime.lib")
    message(WARNING "onnxruntime.lib not found under \"${LOCAL_ONNX_DIR}/lib\". Unzip the matching ORT prebuilt so include/ and lib/ exist, or set LOCAL_ONNX_DIR to your ORT root (e.g. .../v1.25.0/x86_64 if you keep that layout).")
endif()

set(LOCALRVC_CUDA_RUNTIME_DIR "${PROJECT_SOURCE_DIR}/External/cuda/v12.9" CACHE PATH
    "CUDA runtime DLL folder (cudart64_*.dll, cublas64_*.dll, …) — root or bin/ or bin/x64/")
set(LOCALRVC_CUDNN_RUNTIME_DIR "${PROJECT_SOURCE_DIR}/External/cudnn/v9.10" CACHE PATH
    "cuDNN DLL folder — root or bin/ or bin/x64/")
set(LOCALRVC_TENSORRT_RUNTIME_DIR "${PROJECT_SOURCE_DIR}/External/tensorrt/lib" CACHE PATH
    "TensorRT lib directory (nvinfer.dll, …) copied next to LocalRVC.exe")

set(PROJECT_SOURCES
        main.cpp
        app_fonts.qrc
        mainwindow.cpp
        mainwindow.h
        mainwindow.ui
)

set(LOCAL_RVC_SOURCES
    "${LOCAL_RVC_DIR}/local_audio_extend.cpp"
    "${LOCAL_RVC_DIR}/local_audio_extend.h"
    "${LOCAL_RVC_DIR}/local_onnx_backend.cpp"
    "${LOCAL_RVC_DIR}/local_onnx_backend.h"
    "${LOCAL_RVC_DIR}/local_wav_io.cpp"
    "${LOCAL_RVC_DIR}/local_wav_io.h"
)

if(${QT_VERSION_MAJOR} GREATER_EQUAL 6)
    qt_add_executable(LocalRVC
        MANUAL_FINALIZATION
        ${PROJECT_SOURCES}
    )
else()
    if(ANDROID)
        add_library(LocalRVC SHARED
            ${PROJECT_SOURCES}
        )
    else()
        add_executable(LocalRVC
            ${PROJECT_SOURCES}
        )
    endif()
endif()

target_sources(LocalRVC PRIVATE ${LOCAL_RVC_SOURCES})
target_compile_definitions(LocalRVC PRIVATE USE_LOCAL_RVC ORT_API_MANUAL_INIT)
target_compile_definitions(LocalRVC PRIVATE
    $<$<NOT:$<CONFIG:Debug>>:QT_NO_DEBUG_OUTPUT>)
target_include_directories(LocalRVC PRIVATE
    "${LOCAL_ONNX_DIR}/include"
    "${LOCAL_RVC_DIR}"
)
target_link_libraries(LocalRVC PRIVATE "${LOCAL_ONNX_DIR}/lib/onnxruntime.lib")
if(WIN32 AND EXISTS "${LOCAL_ONNX_DIR}/lib")
    file(GLOB LOCALRVC_ORT_DLLS "${LOCAL_ONNX_DIR}/lib/onnxruntime*.dll")
    foreach(_ort_dll IN LISTS LOCALRVC_ORT_DLLS)
        get_filename_component(_ort_dll_name "${_ort_dll}" NAME)
        add_custom_command(TARGET LocalRVC POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_ort_dll}"
                "$<TARGET_FILE_DIR:LocalRVC>/${_ort_dll_name}")
    endforeach()
endif()

function(localrvc_post_build_copy_dlls_from_dir _dir _label)
    if(NOT EXISTS "${_dir}")
        return()
    endif()
    file(GLOB _localrvc_dlls
        "${_dir}/*.dll"
        "${_dir}/bin/*.dll"
        "${_dir}/bin/x64/*.dll"
        "${_dir}/lib/x64/*.dll"
        "${_dir}/lib/*.dll"
        "${_dir}/cuda/bin/*.dll"
        "${_dir}/cuda/bin/x64/*.dll")
    list(LENGTH _localrvc_dlls _localrvc_dll_count)
    if(_localrvc_dll_count EQUAL 0)
        message(WARNING "localrvc_post_build_copy_dlls_from_dir [${_label}]: no *.dll under \"${_dir}\" (try bin/ or bin/x64/).")
        return()
    endif()
    foreach(_dll IN LISTS _localrvc_dlls)
        get_filename_component(_dll_name "${_dll}" NAME)
        add_custom_command(TARGET LocalRVC POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_dll}"
                "$<TARGET_FILE_DIR:LocalRVC>/${_dll_name}")
    endforeach()
    message(STATUS "Post-build [${_label}]: ${_localrvc_dll_count} DLL(s) from \"${_dir}\"")
endfunction()

if(WIN32)
    localrvc_post_build_copy_dlls_from_dir("${LOCALRVC_CUDA_RUNTIME_DIR}" "CUDA runtime")
    localrvc_post_build_copy_dlls_from_dir("${LOCALRVC_CUDNN_RUNTIME_DIR}" "cuDNN")
    localrvc_post_build_copy_dlls_from_dir("${LOCALRVC_TENSORRT_RUNTIME_DIR}" "TensorRT")
    if(DEFINED ENV{CUDA_PATH})
        file(TO_CMAKE_PATH "$ENV{CUDA_PATH}" _LOCALRVC_CUDA_PATH)
        if(EXISTS "${_LOCALRVC_CUDA_PATH}/bin")
            file(GLOB _LOCALRVC_CUDA_ORT_DEPS
                "${_LOCALRVC_CUDA_PATH}/bin/cudart64_*.dll"
                "${_LOCALRVC_CUDA_PATH}/bin/cublas64_*.dll"
                "${_LOCALRVC_CUDA_PATH}/bin/cublasLt64_*.dll"
                "${_LOCALRVC_CUDA_PATH}/bin/cusparse64_*.dll"
                "${_LOCALRVC_CUDA_PATH}/bin/curand64_*.dll"
                "${_LOCALRVC_CUDA_PATH}/bin/cusolver64_*.dll"
                "${_LOCALRVC_CUDA_PATH}/bin/cufft64_*.dll"
                "${_LOCALRVC_CUDA_PATH}/bin/nvrtc64_*.dll")
            foreach(_cdll IN LISTS _LOCALRVC_CUDA_ORT_DEPS)
                get_filename_component(_cdll_name "${_cdll}" NAME)
                add_custom_command(TARGET LocalRVC POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${_cdll}"
                        "$<TARGET_FILE_DIR:LocalRVC>/${_cdll_name}")
            endforeach()
            message(STATUS "CUDA_PATH=\"${_LOCALRVC_CUDA_PATH}\" — post-build copies matching CUDA runtime DLLs from bin/ next to LocalRVC.exe (for ORT TensorRT/CUDA EP).")
        else()
            message(WARNING "CUDA_PATH is set but \"${_LOCALRVC_CUDA_PATH}/bin\" not found; ORT may fail loading cublas64_12.dll etc.")
        endif()
    else()
        message(STATUS "CUDA_PATH not set; External/cuda/v12.9 (LOCALRVC_CUDA_RUNTIME_DIR) + cuDNN v9.10 should supply DLLs, or set CUDA_PATH for Toolkit bin/.")
    endif()
endif()

set(PUT_AFTER_CMAKEBUILD_DIR "${CMAKE_CURRENT_SOURCE_DIR}/put_this_aftercmakebuild")
if(EXISTS "${PUT_AFTER_CMAKEBUILD_DIR}")
    add_custom_command(TARGET LocalRVC POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${PUT_AFTER_CMAKEBUILD_DIR}"
            "$<TARGET_FILE_DIR:LocalRVC>")
endif()

target_link_libraries(LocalRVC
    PRIVATE
        Qt${QT_VERSION_MAJOR}::Widgets
        Qt${QT_VERSION_MAJOR}::Multimedia
        Qt${QT_VERSION_MAJOR}::Charts
)

if(QT_VERSION_MAJOR EQUAL 6)
    if(COMMAND qt_generate_deploy_app_script)
        qt_generate_deploy_app_script(
            TARGET LocalRVC
            OUTPUT_SCRIPT _qt_deploy_script
            NO_UNSUPPORTED_PLATFORM_ERROR
        )
        install(SCRIPT "${_qt_deploy_script}")
    endif()
endif()

if(${QT_VERSION} VERSION_LESS 6.1.0)
  set(BUNDLE_ID_OPTION MACOSX_BUNDLE_GUI_IDENTIFIER com.example.LocalRVC)
endif()
set_target_properties(LocalRVC PROPERTIES
    ${BUNDLE_ID_OPTION}
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
    MACOSX_BUNDLE TRUE
    WIN32_EXECUTABLE TRUE
)

include(GNUInstallDirs)
install(TARGETS LocalRVC
    BUNDLE DESTINATION .
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

if(QT_VERSION_MAJOR EQUAL 6)
    qt_finalize_executable(LocalRVC)
endif()
