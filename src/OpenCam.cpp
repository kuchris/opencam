#include "Camera.h"

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mfvirtualcamera.h>
#include <wrl/client.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string_view>
#include <thread>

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

HRESULT ReadMovingVideo(IMFMediaSource* source)
{
    ComPtr<IMFSourceReader> reader;
    RETURN_IF_FAILED(Report(L"Open preview", MFCreateSourceReaderFromMediaSource(source, nullptr, &reader)));
    ComPtr<IMFMediaType> type;
    RETURN_IF_FAILED(reader->GetCurrentMediaType(firstVideoStream, &type));
    UINT32 frameWidth = 0;
    UINT32 frameHeight = 0;
    RETURN_IF_FAILED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &frameWidth, &frameHeight));
    if (frameWidth != width || frameHeight != height) return MF_E_INVALIDMEDIATYPE;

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
        if (length < width * height) return MF_E_BUFFERTOOSMALL;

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
    ComPtr<IMFMediaSource> source;
    RETURN_IF_FAILED(activation->ActivateObject(IID_PPV_ARGS(&source)));
    const HRESULT result = ReadMovingVideo(source.Get());
    activation->ShutdownObject();
    return result;
}

HRESULT CheckCamera()
{
    ComPtr<IMFActivate> camera;
    for (int attempt = 0; attempt < 25; ++attempt)
    {
        RETURN_IF_FAILED(FindCamera(&camera, true));
        if (camera) break;
        std::this_thread::sleep_for(200ms);
    }
    if (!camera) return Report(L"Find OpenCam in the Windows camera list", MF_E_NOT_FOUND);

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
        std::wprintf(L"OpenCam is running. Choose OpenCam in your Windows camera app.\n"
                     L"Press Enter to close the camera.\n");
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
    if (command == L"--verify-session") return RunCamera(true);
    if (command.empty()) return RunCamera(false);
    std::fwprintf(stderr, L"Usage: OpenCam.exe [--self-test | --verify-session | --check]\n");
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
    if (FAILED(result) && argc == 1 && GetConsoleWindow())
    {
        std::fwprintf(stderr, L"Press Enter to exit.\n");
        std::getwchar();
    }
    return FAILED(result) ? 1 : 0;
}
