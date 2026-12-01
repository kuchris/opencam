# 用 iPhone 瀏覽器同 WebRTC 傳送畫面

iPhone 掃碼後用瀏覽器開相機，畫面經區域網絡直接傳到 Windows，再交俾 OpenCam 虛擬攝影機。手機配對頁由 Windows 經 HTTPS 提供，首次連線需要喺 iPhone 安裝同信任該部電腦嘅 OpenCam 憑證。

首輪真機驗證亦確認 iOS Chrome 可以配對同傳送畫面。

Windows 將接收頁嵌入 OpenCam 嘅 WebView2 視窗，配對同虛擬攝影機由同一個程式啟動同關閉。呢個選擇需要 WebView2 Runtime，並將配對、預覽同攝影機生命週期放喺同一個 Windows 視窗。
