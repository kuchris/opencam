# 用 Windows Media Foundation 提供虛擬攝影機

OpenCam 用 Windows 11 Media Foundation 註冊目前使用者嘅虛擬攝影機，Windows 攝影機應用程式可以直接開啟佢。呢個選擇將 Windows 11 定為最低版本，換取 OpenCam 自己提供攝影機裝置，減少安裝及操作第三方攝影機程式嘅步驟。Windows Camera Frame Server 會載入 OpenCam 嘅媒體來源，所以首次安裝需要管理員權限登記 COM 元件。

[Microsoft 虛擬攝影機 API](https://learn.microsoft.com/en-us/windows/win32/api/mfvirtualcamera/nf-mfvirtualcamera-mfcreatevirtualcamera) · [Microsoft 虛擬攝影機範例](https://github.com/microsoft/Windows-Camera/tree/master/Samples/VirtualCamera)
