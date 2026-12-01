# OpenCam handover

OpenCam turns an iPhone into a free, video-only webcam for meetings on Windows 11 x64. The user asked for one Windows app to open. `OpenCam.exe` shows the pairing QR code and the phone preview in its own window. Meeting audio uses a separate microphone.

The implementation is on `main` at `fd312b8` (`Initial OpenCam Windows webcam app`). The latest build was installed on the development PC. [README.md](../README.md) has the user guide, [CONTEXT.md](../CONTEXT.md) has the glossary, and [the ADRs](adr/) explain the Windows camera and browser choices.

## Build and run

1. Build with Visual Studio 2022 Build Tools (MSVC x64), Windows SDK 10.0.22000 or newer, and .NET 10 SDK. The installed app uses .NET 10 Desktop Runtime, ASP.NET Core Runtime, and Edge WebView2 Runtime.
2. From the repository root, run `Build-OpenCam.cmd`. The output goes to `build\windows-x64`.
3. Close OpenCam before running `Install-OpenCam.cmd`. Setup requires administrator approval and places the app in `%ProgramFiles%\OpenCam`. It registers `OpenCamSource.dll` under HKLM so Windows Camera Frame Server can load it from a protected path. It adds an inbound firewall rule for the app on TCP 8765, scoped to `Private` networks and `LocalSubnet`.
4. Connect both devices to the same reachable subnet and use the **Private** network profile on Windows. Open `%ProgramFiles%\OpenCam\OpenCam.exe` as the Windows account that will host the meeting. If Windows picked the wrong adapter, pass `--ip <Windows LAN IPv4>` to `OpenCam.exe`.
5. The first time, download `OpenCam-Trust.mobileconfig` under **First time? Install the certificate** in the Windows window and follow the README to install and trust it on the iPhone. Scan the current QR code, open the page in the iPhone browser, tap **Start streaming**, and allow the camera. Keep the OpenCam window open during use. The camera is called **OpenCam (Windows Virtual Camera)** in Windows Settings and camera pickers.

Closing the OpenCam window ends the normal camera session. `Install-OpenCam.cmd -Uninstall` removes the installed app, COM registration, and firewall rule. The iPhone trust profile is managed on the phone.

## Code map and data flow

| File | Role |
| --- | --- |
| [app/Program.cs](../app/Program.cs) | WinForms entry point, embedded WebView2 window, and shutdown. |
| [app/Receiver.cs](../app/Receiver.cs) | Kestrel listeners, pairing endpoints, session QR generation, and the hidden `OpenCam.CameraHost.exe` process. The Windows UI uses `127.0.0.1:8764`. The phone uses HTTPS on the selected LAN address at TCP 8765. |
| [app/Pairing.cs](../app/Pairing.cs), [app/LocalHttps.cs](../app/LocalHttps.cs) | Separate per-launch credentials for the desktop and phone. The local CA private key is persisted in the Windows current user's Personal certificate store. The iPhone profile contains the public CA certificate. The CA carries critical name constraints that permit only private IPv4 ranges (plus the reserved `invalid` DNS name) and exclude all IPv6, so it cannot vouch for websites. Older unconstrained roots are replaced and their keys deleted on the next launch. |
| [app/wwwroot/phone.js](../app/wwwroot/phone.js), [app/wwwroot/desktop.js](../app/wwwroot/desktop.js) | Video-only browser capture, WebRTC offer and answer, and conversion of received frames to NV12 at the chosen quality. The phone polls `/phone/quality` every 2 s and applies new capture constraints and a WebRTC bitrate cap live. WebRTC carries the video directly over the LAN. |
| [app/Quality.cs](../app/Quality.cs) | Quality presets (720p30, 1080p30, 1080p60) with bitrates, and the saved choice in `%LOCALAPPDATA%\OpenCam\settings.json`. |
| [app/CameraPipe.cs](../app/CameraPipe.cs), [camera/OpenCamSource.cpp](../camera/OpenCamSource.cpp) | The Windows receiver passes the newest frame through a local named pipe. Each pipe frame is an 8-byte header (`NV12` magic, width, height) plus pixels. The Frame Server COM media source offers 1080p/720p at 30 or 60 fps and 360p30, reads the pipe, scales the newest frame bilinearly to the app's format, and emits Media Foundation samples. It generates moving color bars when there is no fresh phone frame. |
| [camera/OpenCam.cpp](../camera/OpenCam.cpp) | Camera host and diagnostics. OpenCam.exe always starts it as a hidden child process; it is not run on its own except for the diagnostics below. It registers the virtual camera for the current user with a session lifetime. |

The QR link is valid for the current run. Generate a new QR from the window after relaunching. Certificates and generated pairing artifacts are machine-local. Use the ordinary build and install scripts when updating the installed copy.

## Verification at handover

- **Real iPhone, previous Windows UI.** The user confirmed that iOS Chrome paired and ultimately showed live video through the Windows camera. An earlier screenshot showed test bars, then the user confirmed it worked. The cause of that temporary state was undetermined.
- **Latest single-window build.** An automated smoke test opened the installed WinForms window, decoded its QR, checked HTTPS, connected a browser with a simulated phone camera, and read that video from the Windows virtual camera in another browser. Closing OpenCam removed the camera from Windows enumeration.
- **Remaining device check.** Repeat the genuine iPhone Chrome flow against the installed single-window version, then select OpenCam in the user's actual meeting client. Those two checks were still outstanding at handover.

With OpenCam closed, run these native checks from a normal PowerShell window under the meeting user's account. The session check requires the COM media source to be installed.

```powershell
.\build\windows-x64\OpenCam.CameraHost.exe --self-test
.\build\windows-x64\OpenCam.CameraHost.exe --verify-session
```

If Windows shows moving color bars, the virtual camera is active and is using its fallback. A live image in the OpenCam window with **Receiving iPhone video** points to the NV12 upload and named-pipe path between `desktop.js`, `CameraPipe.cs`, and `OpenCamSource.cpp`. If the window is still waiting for video, check the current HTTPS QR, the trusted iPhone profile and camera permission, the selected Windows LAN address, and the **Private** firewall profile. If Windows cannot list the camera, start with `--verify-session` and the COM registration in [Install-OpenCam.ps1](../Install-OpenCam.ps1).
