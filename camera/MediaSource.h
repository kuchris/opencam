#pragma once

#include <mfidl.h>

namespace opencam
{
// Creates the camera's Media Foundation source: one video stream offering every entry in videoFormats,
// fed from PhoneFrames or the test pattern. CameraActivation calls this for Windows Camera Frame Server.
HRESULT CreateCameraSource(IMFAttributes* activationAttributes, IMFMediaSource** source);
}
