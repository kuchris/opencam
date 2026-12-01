// OpenCam.CameraHost.exe: registers the OpenCam virtual camera for as long as OpenCam.exe keeps it running,
// and runs the command-line diagnostics in Diagnostics.cpp.
#include "Camera.h"
#include "Diagnostics.h"
#include "Report.h"

#include <mfapi.h>
#include <mferror.h>
#include <mfvirtualcamera.h>
#include <wrl/client.h>

#include <chrono>
#include <cstdio>
#include <memory>
#include <string_view>
#include <thread>

namespace
{
using Microsoft::WRL::ComPtr;
using namespace opencam;
using namespace std::chrono_literals;

struct CameraSession
{
    ComPtr<IMFVirtualCamera> device;

    ~CameraSession()
    {
        if (device) device->Shutdown();
    }
};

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
