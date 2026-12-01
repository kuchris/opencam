#pragma once

#include <mfidl.h>
#include <wrl/client.h>

// Checks run by OpenCam.CameraHost.exe from the command line. See the README's Diagnostics section.
namespace opencam
{
// Finds OpenCam in the Windows camera list; *match is empty when it isn't there.
HRESULT FindCamera(Microsoft::WRL::ComPtr<IMFActivate>* match, bool printName = false);

// --self-test: loads the local OpenCamSource.dll and checks every format, scaling and frame rate.
// OpenCam must be closed, because the test serves the camera pipe itself.
HRESULT SelfTest();

// --check: reads moving video from OpenCam through the Windows camera list.
HRESULT CheckCamera();

// --measure: while OpenCam is streaming, reports samples and new phone frames per second in each format.
HRESULT MeasureCamera();
}
