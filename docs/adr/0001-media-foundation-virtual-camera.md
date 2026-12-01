# Provide the virtual camera with Windows Media Foundation

OpenCam uses Windows 11 Media Foundation to register a virtual camera for the current user, which Windows camera apps can open directly. This makes Windows 11 the minimum version, in exchange for OpenCam providing its own camera device and avoiding third-party camera software. Windows Camera Frame Server loads OpenCam's media source, so the first install needs administrator rights to register the COM component.

[Microsoft virtual camera API](https://learn.microsoft.com/en-us/windows/win32/api/mfvirtualcamera/nf-mfvirtualcamera-mfcreatevirtualcamera) · [Microsoft virtual camera sample](https://github.com/microsoft/Windows-Camera/tree/master/Samples/VirtualCamera)
