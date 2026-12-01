#include "Camera.h"

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mfvirtualcamera.h>
#include <wrl/client.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string_view>
#include <thread>
#include <vector>

namespace
{
using Microsoft::WRL::ComPtr;
using namespace opencam;
using namespace std::chrono_literals;
constexpr DWORD firstVideoStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);

struct CameraList
{
    IMFActivate** devices = nullptr;
    UINT32 size = 0;

    ~CameraList()
    {
        for (UINT32 i = 0; i < size; ++i) devices[i]->Release();
        CoTaskMemFree(devices);
    }
};

struct CameraSession
{
    ComPtr<IMFVirtualCamera> device;

    ~CameraSession()
    {
        if (device) device->Shutdown();
    }
};

HRESULT Report(const wchar_t* step, HRESULT result)
{
    if (FAILED(result)) std::fwprintf(stderr, L"%ls failed (0x%08lX).\n", step, static_cast<unsigned long>(result));
    return result;
}

HRESULT FindCamera(ComPtr<IMFActivate>* match, bool printName = false)
{
    match->Reset();
    ComPtr<IMFAttributes> criteria;
    RETURN_IF_FAILED(MFCreateAttributes(&criteria, 1));
    RETURN_IF_FAILED(criteria->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
        MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID));
    CameraList list;
    RETURN_IF_FAILED(MFEnumDeviceSources(criteria.Get(), &list.devices, &list.size));
    for (UINT32 i = 0; i < list.size; ++i)
    {
        wchar_t* rawName = nullptr;
        UINT32 nameLength = 0;
        if (FAILED(list.devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME,
            &rawName, &nameLength))) continue;
        const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> name(rawName, CoTaskMemFree);
        const std::wstring_view label(rawName, nameLength);
        if (label == cameraName || label.starts_with(L"OpenCam "))
        {
            *match = list.devices[i];
            if (printName) std::wprintf(L"Windows found %ls.\n", name.get());
            break;
        }
    }
    return S_OK;
}

HRESULT SelectFormat(IMFSourceReader* reader, const VideoFormat& format)
{
    for (DWORD index = 0;; ++index)
    {
        ComPtr<IMFMediaType> type;
        const HRESULT found = reader->GetNativeMediaType(firstVideoStream, index, &type);
        if (found == MF_E_NO_MORE_TYPES) return Report(L"Find the requested format", MF_E_INVALIDMEDIATYPE);
        RETURN_IF_FAILED(found);
        UINT32 width = 0, height = 0, numerator = 0, denominator = 0;
        RETURN_IF_FAILED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &width, &height));
        RETURN_IF_FAILED(MFGetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, &numerator, &denominator));
        if (width == format.width && height == format.height && denominator &&
            numerator / denominator == format.framesPerSecond)
            return Report(L"Select format", reader->SetCurrentMediaType(firstVideoStream, nullptr, type.Get()));
    }
}

HRESULT OpenPreview(IMFMediaSource* source, const VideoFormat* format, ComPtr<IMFSourceReader>* reader,
    UINT32* width, UINT32* height)
{
    RETURN_IF_FAILED(Report(L"Open preview", MFCreateSourceReaderFromMediaSource(source, nullptr, &*reader)));
    if (format) RETURN_IF_FAILED(SelectFormat(reader->Get(), *format));
    ComPtr<IMFMediaType> type;
    RETURN_IF_FAILED((*reader)->GetCurrentMediaType(firstVideoStream, &type));
    RETURN_IF_FAILED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, width, height));
    if (format && (*width != format->width || *height != format->height)) return MF_E_INVALIDMEDIATYPE;
    return S_OK;
}

HRESULT ReadMovingVideo(IMFMediaSource* source, const VideoFormat* format = nullptr)
{
    ComPtr<IMFSourceReader> reader;
    UINT32 frameWidth = 0;
    UINT32 frameHeight = 0;
    RETURN_IF_FAILED(OpenPreview(source, format, &reader, &frameWidth, &frameHeight));

    std::uint32_t firstChecksum = 0;
    LONGLONG firstTimestamp = 0;
    unsigned int framesRead = 0;
    for (int attempt = 0; attempt < 24; ++attempt)
    {
        DWORD flags = 0;
        LONGLONG timestamp = 0;
        ComPtr<IMFSample> sample;
        RETURN_IF_FAILED(Report(L"Read preview frame", reader->ReadSample(firstVideoStream,
            0, nullptr, &flags, &timestamp, &sample)));
        if (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM)) break;
        if (!sample) continue;

        ComPtr<IMFMediaBuffer> buffer;
        RETURN_IF_FAILED(sample->ConvertToContiguousBuffer(&buffer));
        BYTE* bytes = nullptr;
        DWORD length = 0;
        RETURN_IF_FAILED(buffer->Lock(&bytes, nullptr, &length));
        std::uint32_t checksum = 2166136261u;
        for (DWORD i = 0; i < length; ++i) checksum = (checksum ^ bytes[i]) * 16777619u;
        RETURN_IF_FAILED(buffer->Unlock());
        if (length < frameWidth * frameHeight) return MF_E_BUFFERTOOSMALL;

        if (++framesRead == 1)
        {
            firstChecksum = checksum;
            firstTimestamp = timestamp;
        }
        else if (checksum != firstChecksum && timestamp > firstTimestamp)
        {
            std::wprintf(L"Read %u changing %u x %u preview frames.\n", framesRead, frameWidth, frameHeight);
            return S_OK;
        }
    }
    return Report(L"Verify that preview frames change", E_FAIL);
}

// Stands in for OpenCam.exe: serves 1920 x 1080 frames of one colour through the camera pipe.
class FakePhone
{
public:
    static constexpr BYTE luma = 81;
    static constexpr BYTE blue = 90;
    static constexpr BYTE red = 240;

    HRESULT Start()
    {
        pipe_ = CreateNamedPipeW(pipeName, PIPE_ACCESS_OUTBOUND | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_BYTE | PIPE_WAIT, 1, maxWidth * maxHeight * 4, 0, 0, nullptr);
        if (pipe_ == INVALID_HANDLE_VALUE)
        {
            std::fwprintf(stderr, L"Close OpenCam before running the self-test.\n");
            return Report(L"Create the test pipe", HRESULT_FROM_WIN32(GetLastError()));
        }
        worker_ = std::thread([this] {
            Serve();
            done_ = true;
        });
        return S_OK;
    }

    ~FakePhone()
    {
        stop_ = true;
        if (worker_.joinable())
        {
            // The worker may be blocked waiting for a connection; cancel its pipe call until it exits.
            while (!done_)
            {
                CancelSynchronousIo(worker_.native_handle());
                std::this_thread::sleep_for(10ms);
            }
            worker_.join();
        }
        if (pipe_ != INVALID_HANDLE_VALUE) CloseHandle(pipe_);
    }

private:
    void Serve()
    {
        std::vector<BYTE> frame(sizeof(FrameHeader) + maxWidth * maxHeight * 3 / 2, luma);
        const FrameHeader header{frameMagic, static_cast<WORD>(maxWidth), static_cast<WORD>(maxHeight)};
        std::memcpy(frame.data(), &header, sizeof header);
        BYTE* chroma = frame.data() + sizeof header + maxWidth * maxHeight;
        for (DWORD i = 0; i < maxWidth * maxHeight / 2; i += 2)
        {
            chroma[i] = blue;
            chroma[i + 1] = red;
        }
        // Each check opens a new camera source, which reconnects to the pipe.
        while (!stop_)
        {
            if (!ConnectNamedPipe(pipe_, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED) return;
            DWORD written = 0;
            auto next = std::chrono::steady_clock::now();
            while (!stop_ && WriteFile(pipe_, frame.data(), static_cast<DWORD>(frame.size()), &written, nullptr))
            {
                next += std::chrono::microseconds(16'667);
                std::this_thread::sleep_until(next);
                // Change one byte so each frame is distinguishable, like real video.
                frame[sizeof(FrameHeader)] = static_cast<BYTE>(luma + (++counter_ & 1));
            }
            DisconnectNamedPipe(pipe_);
        }
    }

    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    std::thread worker_;
    std::atomic<bool> stop_ = false;
    std::atomic<bool> done_ = false;
    unsigned counter_ = 0;
};

// Checks that a phone frame reaches the camera, scaled to the selected format.
HRESULT ReadPhoneFrame(IMFMediaSource* source, const VideoFormat& format)
{
    ComPtr<IMFSourceReader> reader;
    UINT32 width = 0;
    UINT32 height = 0;
    RETURN_IF_FAILED(OpenPreview(source, &format, &reader, &width, &height));
    for (int attempt = 0; attempt < 90; ++attempt)
    {
        DWORD flags = 0;
        LONGLONG timestamp = 0;
        ComPtr<IMFSample> sample;
        RETURN_IF_FAILED(Report(L"Read phone frame", reader->ReadSample(firstVideoStream,
            0, nullptr, &flags, &timestamp, &sample)));
        if (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM)) break;
        if (!sample) continue;
        ComPtr<IMFMediaBuffer> buffer;
        RETURN_IF_FAILED(sample->GetBufferByIndex(0, &buffer));
        ComPtr<IMF2DBuffer> image;
        RETURN_IF_FAILED(buffer.As(&image));
        BYTE* pixels = nullptr;
        LONG stride = 0;
        RETURN_IF_FAILED(image->Lock2D(&pixels, &stride));
        const BYTE y = pixels[stride * static_cast<LONG>(height / 2) + width / 2];
        const BYTE* uv = pixels + stride * static_cast<LONG>(height + height / 4) + (width / 2 & ~1u);
        const bool match = y == FakePhone::luma && uv[0] == FakePhone::blue && uv[1] == FakePhone::red;
        RETURN_IF_FAILED(image->Unlock2D());
        if (match)
        {
            std::wprintf(L"Scaled a 1920 x 1080 phone frame to %u x %u at %u fps.\n", width, height,
                format.framesPerSecond);
            return S_OK;
        }
    }
    return Report(L"Receive a phone frame through the pipe", E_FAIL);
}

struct Rates
{
    double samples = 0;
    double phoneFrames = 0;
    double testFrames = 0;
};

// Reads from a camera source for a few seconds and counts delivered samples and new phone frames.
HRESULT MeasureRate(IMFMediaSource* source, const VideoFormat& format, Rates* rates)
{
    ComPtr<IMFSourceReader> reader;
    UINT32 width = 0;
    UINT32 height = 0;
    RETURN_IF_FAILED(OpenPreview(source, &format, &reader, &width, &height));
    unsigned samples = 0, phoneFrames = 0, testFrames = 0;
    std::uint32_t previous = 0;
    const auto start = std::chrono::steady_clock::now();
    auto counting = start;
    while (std::chrono::steady_clock::now() - start < 4s)
    {
        DWORD flags = 0;
        LONGLONG timestamp = 0;
        ComPtr<IMFSample> sample;
        RETURN_IF_FAILED(Report(L"Read the camera", reader->ReadSample(firstVideoStream, 0, nullptr, &flags, &timestamp, &sample)));
        if (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM)) return E_FAIL;
        if (!sample) continue;
        // Ignore the first second while the stream settles.
        if (std::chrono::steady_clock::now() - start < 1s)
        {
            counting = std::chrono::steady_clock::now();
            continue;
        }
        ComPtr<IMFMediaBuffer> buffer;
        RETURN_IF_FAILED(sample->GetBufferByIndex(0, &buffer));
        ComPtr<IMF2DBuffer> image;
        RETURN_IF_FAILED(buffer.As(&image));
        BYTE* pixels = nullptr;
        LONG stride = 0;
        RETURN_IF_FAILED(image->Lock2D(&pixels, &stride));
        std::uint32_t checksum = 2166136261u;
        for (UINT32 y = 0; y < height; y += 7)
            for (UINT32 x = 0; x < width; x += 13) checksum = (checksum ^ pixels[stride * static_cast<LONG>(y) + x]) * 16777619u;
        // The test pattern's first two colour bars have these exact luma values.
        const bool test = pixels[0] == 180 && pixels[width / 8 + 1] == 162;
        RETURN_IF_FAILED(image->Unlock2D());
        ++samples;
        if (test) ++testFrames;
        else if (checksum != previous) ++phoneFrames;
        previous = checksum;
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - counting).count();
    *rates = {samples / seconds, phoneFrames / seconds, testFrames / seconds};
    std::wprintf(L"%u x %u @ %u: %.1f samples/s, %.1f new phone frames/s, %.1f test-pattern frames/s\n",
        width, height, format.framesPerSecond, rates->samples, rates->phoneFrames, rates->testFrames);
    return S_OK;
}

HRESULT SelfTest()
{
    wchar_t executable[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(nullptr, executable, ARRAYSIZE(executable));
    if (!length || length >= ARRAYSIZE(executable)) return HRESULT_FROM_WIN32(GetLastError());
    const auto sourcePath = std::filesystem::path(executable).parent_path() / sourceFileName;
    const HMODULE module = LoadLibraryExW(sourcePath.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) return Report(L"Load local media source", HRESULT_FROM_WIN32(GetLastError()));

    // Keep the media-source DLL loaded until process exit so asynchronous callbacks can drain.
    using GetFactory = HRESULT(WINAPI*)(REFCLSID, REFIID, void**);
    const auto getFactory = reinterpret_cast<GetFactory>(GetProcAddress(module, "DllGetClassObject"));
    if (!getFactory) return HRESULT_FROM_WIN32(GetLastError());
    ComPtr<IClassFactory> factory;
    RETURN_IF_FAILED(getFactory(cameraClsid, IID_PPV_ARGS(&factory)));
    ComPtr<IMFActivate> activation;
    RETURN_IF_FAILED(factory->CreateInstance(nullptr, IID_PPV_ARGS(&activation)));
    // A source reader shuts its media source down when released, so each check gets a fresh source.
    const auto check = [&](auto&& read) {
        ComPtr<IMFMediaSource> source;
        RETURN_IF_FAILED(activation->ActivateObject(IID_PPV_ARGS(&source)));
        const HRESULT result = read(source.Get());
        activation->ShutdownObject();
        return result;
    };
    for (const VideoFormat& format : videoFormats)
        RETURN_IF_FAILED(check([&](IMFMediaSource* source) { return ReadMovingVideo(source, &format); }));
    FakePhone phone;
    RETURN_IF_FAILED(phone.Start());
    for (const VideoFormat& format : {videoFormats[0], videoFormats[2], videoFormats[4]})
        RETURN_IF_FAILED(check([&](IMFMediaSource* source) { return ReadPhoneFrame(source, format); }));
    for (const VideoFormat& format : videoFormats)
    {
        RETURN_IF_FAILED(check([&](IMFMediaSource* source) {
            Rates rates;
            RETURN_IF_FAILED(MeasureRate(source, format, &rates));
            return rates.samples >= format.framesPerSecond * 0.9 ? S_OK : Report(L"Reach the format's frame rate", E_FAIL);
        }));
    }
    return S_OK;
}

HRESULT WaitForCamera(ComPtr<IMFActivate>* camera)
{
    for (int attempt = 0; attempt < 25; ++attempt)
    {
        RETURN_IF_FAILED(FindCamera(camera, true));
        if (*camera) return S_OK;
        std::this_thread::sleep_for(200ms);
    }
    return Report(L"Find OpenCam in the Windows camera list", MF_E_NOT_FOUND);
}

// Measures the live Windows camera while OpenCam is streaming.
HRESULT MeasureCamera()
{
    ComPtr<IMFActivate> camera;
    RETURN_IF_FAILED(WaitForCamera(&camera));
    for (const VideoFormat& format : {videoFormats[1], videoFormats[0], videoFormats[3]})
    {
        ComPtr<IMFMediaSource> source;
        RETURN_IF_FAILED(Report(L"Activate OpenCam", camera->ActivateObject(IID_PPV_ARGS(&source))));
        Rates rates;
        const HRESULT result = MeasureRate(source.Get(), format, &rates);
        camera->ShutdownObject();
        RETURN_IF_FAILED(result);
    }
    return S_OK;
}

HRESULT CheckCamera()
{
    ComPtr<IMFActivate> camera;
    RETURN_IF_FAILED(WaitForCamera(&camera));

    ComPtr<IMFMediaSource> source;
    RETURN_IF_FAILED(Report(L"Activate OpenCam from the Windows camera list",
        camera->ActivateObject(IID_PPV_ARGS(&source))));
    const HRESULT result = ReadMovingVideo(source.Get());
    camera->ShutdownObject();
    return result;
}

HRESULT CloseCamera(CameraSession& session)
{
    const HRESULT result = session.device->Shutdown();
    session.device.Reset();
    return Report(L"Close the virtual camera", result);
}

HRESULT StartCamera(CameraSession& session)
{
    ComPtr<IClassFactory> factory;
    const HRESULT registration = CoGetClassObject(cameraClsid, CLSCTX_INPROC_SERVER, nullptr, IID_PPV_ARGS(&factory));
    if (FAILED(registration))
    {
        std::fwprintf(stderr, L"Run Install-OpenCam.cmd once to register the media source.\n");
        return Report(L"Find the registered media source", registration);
    }

    RETURN_IF_FAILED(Report(L"Create the virtual camera", MFCreateVirtualCamera(
        MFVirtualCameraType_SoftwareCameraSource, MFVirtualCameraLifetime_Session,
        MFVirtualCameraAccess_CurrentUser, cameraName, cameraClsidText, nullptr, 0, &session.device)));
    return Report(L"Start the virtual camera", session.device->Start(nullptr));
}

HRESULT RunCamera(bool verifySession)
{
    SetLastError(ERROR_SUCCESS);
    const HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\OpenCam-A0DD165D-43A5-4A9B-934A-0E411FFB5555");
    const DWORD mutexStatus = GetLastError();
    if (!mutex) return HRESULT_FROM_WIN32(mutexStatus);
    const std::unique_ptr<void, decltype(&CloseHandle)> instance(mutex, CloseHandle);
    if (mutexStatus == ERROR_ALREADY_EXISTS)
    {
        std::fwprintf(stderr, L"OpenCam is already running.\n");
        return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    }

    if (verifySession)
    {
        ComPtr<IMFActivate> unexpected;
        RETURN_IF_FAILED(FindCamera(&unexpected));
        if (unexpected) return Report(L"Check that OpenCam is absent before starting", E_UNEXPECTED);
        std::wprintf(L"OpenCam is absent before starting.\n");
    }

    CameraSession session;
    RETURN_IF_FAILED(StartCamera(session));
    if (!verifySession)
    {
        // OpenCam.exe waits for this line, then closes stdin to stop the camera.
        std::wprintf(L"OpenCam is running.\n");
        std::fflush(stdout);
        std::getwchar();
        return CloseCamera(session);
    }

    const HRESULT preview = CheckCamera();
    RETURN_IF_FAILED(CloseCamera(session));
    for (int attempt = 0; attempt < 25; ++attempt)
    {
        ComPtr<IMFActivate> camera;
        RETURN_IF_FAILED(FindCamera(&camera));
        if (!camera)
        {
            std::wprintf(L"OpenCam is absent after closing.\n");
            return preview;
        }
        std::this_thread::sleep_for(200ms);
    }
    return Report(L"Check that OpenCam disappears after closing", E_FAIL);
}

HRESULT Run(std::wstring_view command)
{
    if (command == L"--self-test") return SelfTest();
    if (command == L"--check") return CheckCamera();
    if (command == L"--measure") return MeasureCamera();
    if (command == L"--verify-session") return RunCamera(true);
    if (command.empty()) return RunCamera(false);
    std::fwprintf(stderr, L"Usage: OpenCam.CameraHost.exe [--self-test | --verify-session | --check | --measure]\n");
    return E_INVALIDARG;
}
}

int wmain(int argc, wchar_t** argv)
{
    if (argc > 2) return 1;
    HRESULT result = Report(L"Initialize COM", CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    if (FAILED(result)) return 1;
    result = Report(L"Start Media Foundation", MFStartup(MF_VERSION));
    if (SUCCEEDED(result))
    {
        result = Report(L"OpenCam", Run(argc == 2 ? argv[1] : L""));
        MFShutdown();
    }
    CoUninitialize();
    return FAILED(result) ? 1 : 0;
}
