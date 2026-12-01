# OpenCam

用 iPhone 瀏覽器經區域網絡傳送畫面到 Windows 11 嘅 `OpenCam (Windows Virtual Camera)`。會議程式可以繼續用電腦或耳機嘅咪。

## 編譯同安裝

編譯需要 Visual Studio 2022 Build Tools 嘅 C++ x64 工具、Windows 11 SDK（10.0.22000 或之後）同 .NET 10 SDK。使用時需要 .NET 10 Desktop Runtime、ASP.NET Core Runtime 同 Microsoft Edge WebView2 Runtime。

1. 執行 `Build-OpenCam.cmd`。
2. 執行 `Install-OpenCam.cmd`，喺 Windows 管理員提示撳「是」。安裝會將程式放到 `%ProgramFiles%\OpenCam`，註冊 COM 媒體來源，並允許私人網絡嘅同一子網連入手機配對用嘅 TCP 8765。

## 用 iPhone 傳畫面

1. 將 iPhone 同 Windows 接上互通嘅區域網絡，Windows 可以用網線。Windows 網絡設定檔要係 **私人**，同一個路由器嘅訪客 Wi-Fi 可能會隔開裝置。
2. 由 Windows 開啟 `%ProgramFiles%\OpenCam\OpenCam.exe`。同一個 OpenCam 視窗會顯示配對碼同手機預覽，會議期間保持視窗開啟。
3. 第一次用，喺 Windows 配對頁展開 **首次連接**，下載 `OpenCam-Trust.mobileconfig`。用你信任嘅方法將檔案傳到 iPhone，例如喺 iPhone Mail 開啟自己寄出嘅附件。喺 **設定 → 已下載描述檔** 安裝，然後喺 **設定 → 一般 → 關於本機 → 憑證信任設定** 開啟 **OpenCam Local Camera** 嘅信任。完成後，同一部 Windows 可以沿用呢個設定。[Apple 安裝描述檔](https://support.apple.com/en-us/102400) · [Apple 憑證信任設定](https://support.apple.com/en-us/102390)
4. 用 iPhone 相機掃 Windows 上嘅配對碼，用 Safari 或 iOS Chrome 開啟，撳 **開始傳送** 並允許用相機。保持瀏覽器開喺呢一頁。iOS Chrome 已經實機驗證。
5. 喺 Windows **設定 → 藍牙與裝置 → 攝影機** 預覽 **OpenCam (Windows Virtual Camera)**，或者喺會議程式揀呢部攝影機。iPhone 未連上或者停止傳送時，會顯示測試彩條。
6. 關閉 OpenCam 視窗，攝影機會從 Windows 清單移除。

如果 QR code 用咗另一張網卡嘅位址，可以喺 PowerShell 用 `& "$env:ProgramFiles\OpenCam\OpenCam.exe" --ip <Windows 區網 IPv4>` 指定 iPhone 可以連到嘅 Windows 位址。

## 驗證同移除

關閉 OpenCam 後，可以喺專案資料夾用 PowerShell 執行以下指令，檢查測試畫面同攝影機啟動前、執行中、關閉後嘅狀態。

```powershell
.\build\windows-x64\OpenCam.CameraHost.exe --self-test
.\build\windows-x64\OpenCam.CameraHost.exe --verify-session
```

關閉 OpenCam 後可用 `Install-OpenCam.cmd -Uninstall` 移除程式、媒體來源登記同防火牆規則。iPhone 嘅 OpenCam 描述檔可喺 **設定 → 一般 → VPN 與裝置管理** 移除。
