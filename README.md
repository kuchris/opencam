# OpenCam

OpenCam streams your iPhone camera over the local network to `OpenCam (Windows Virtual Camera)` on Windows 11. It sends video only; meeting apps keep using your PC or headset microphone.

## Build and install

Building needs Visual Studio 2022 Build Tools with the C++ x64 tools, the Windows 11 SDK (10.0.22000 or later), and the .NET 10 SDK. Running needs the .NET 10 Desktop Runtime, the ASP.NET Core Runtime, and the Microsoft Edge WebView2 Runtime.

1. Run `Build-OpenCam.cmd`.
2. Run `Install-OpenCam.cmd` and choose **Yes** at the Windows administrator prompt. Setup copies the app to `%ProgramFiles%\OpenCam`, registers the COM media source, and allows inbound TCP 8765 for phone pairing from the same subnet on private networks.

## Stream from your iPhone

1. Connect the iPhone and the PC to the same local network. The PC can use Ethernet. The Windows network profile must be **Private**. A router's guest Wi-Fi may isolate devices from each other.
2. On Windows, open `%ProgramFiles%\OpenCam\OpenCam.exe`. One OpenCam window shows the pairing code and the phone preview. Keep it open during your meeting.
3. The first time, expand **First time? Install the certificate** in the OpenCam window and download `OpenCam-Trust.mobileconfig`. Send it to your iPhone in a way you trust, for example as an attachment you email to yourself and open in iPhone Mail. Install it under **Settings → Profile Downloaded**, then turn on trust for **OpenCam Local Camera** under **Settings → General → About → Certificate Trust Settings**. The same PC keeps working after that. [Apple: install a profile](https://support.apple.com/en-us/102400) · [Apple: certificate trust settings](https://support.apple.com/en-us/102390)
4. Scan the pairing code with the iPhone Camera app, open it in Safari or Chrome, tap **Start streaming**, and allow the camera. Keep the page open; the screen stays on while streaming. Use the round button on the preview to switch between the front and back cameras. iOS Chrome has been tested on a real device.
5. Preview **OpenCam (Windows Virtual Camera)** under **Settings → Bluetooth & devices → Cameras** on Windows, or choose it in your meeting app. Test color bars appear while no iPhone is streaming.
6. Close the OpenCam window and the camera disappears from the Windows camera list.

If the pairing code uses the wrong network adapter's address, pass the Windows LAN IPv4 address the iPhone can reach:

```powershell
& "$env:ProgramFiles\OpenCam\OpenCam.exe" --ip <Windows LAN IPv4>
```

## Diagnostics and removal

With OpenCam closed, run these from the project folder in PowerShell. They check the test pattern and that the camera is absent before starting, present while running, and gone after closing.

```powershell
.\build\windows-x64\OpenCam.CameraHost.exe --self-test
.\build\windows-x64\OpenCam.CameraHost.exe --verify-session
```

With OpenCam closed, `Install-OpenCam.cmd -Uninstall` removes the app, the media source registration, and the firewall rule. Remove the OpenCam profile from the iPhone under **Settings → General → VPN & Device Management**.
