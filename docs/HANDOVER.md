# OpenCam handover

OpenCam turns an iPhone into a free, video-only webcam for meetings on Windows 11 x64. `OpenCam.exe` opens one window that shows the pairing QR code, the live phone preview and a video quality picker. The phone side is a web page, so nothing is installed on the iPhone. Meeting audio uses a separate microphone.

The code is on `main` at `06d6567` and published at [github.com/kuchris/opencam](https://github.com/kuchris/opencam) (public, [MIT](../LICENSE)). The latest build is installed on the development PC. [README.md](../README.md) is the user guide, [CONTEXT.md](../CONTEXT.md) the glossary, and [the ADRs](adr/) explain the Windows camera and browser choices. The UI, messages and docs are in English.

## Build and run

1. Build with Visual Studio 2022 Build Tools (MSVC x64), Windows SDK 10.0.22000 or newer, and the .NET 10 SDK. The installed app needs the .NET 10 Desktop Runtime, ASP.NET Core Runtime and Edge WebView2 Runtime.
2. From the repository root, run `Build-OpenCam.cmd`. Output goes to `build\windows-x64`. The script fails if any file that setup needs is missing. The `'vswhere.exe' is not recognized` line printed by `vcvars64.bat` is harmless.
3. Close OpenCam, then run `Install-OpenCam.cmd` and approve the administrator prompt. Setup:
   - stops Windows Camera Frame Server, which otherwise keeps the old `OpenCamSource.dll` loaded and running
   - copies the app to `%ProgramFiles%\OpenCam`; a file that is still locked is renamed to `*.old` and removed on the next run
   - copies every `.html`, `.js` and `.css` file the build produced into `wwwroot`, and removes pages an earlier version installed that the build no longer has, so adding a page needs no setup change
   - registers `OpenCamSource.dll` under HKLM so Frame Server can load it from a protected path
   - adds an inbound firewall rule for `OpenCam.exe` on TCP 8765 (`$phonePort`, which must match `Receiver.PhonePort`), limited to `Private` networks and `LocalSubnet`. The rule keeps its legacy name `OpenCamPhone-LAN-TCP-8765` so existing installs don't end up with two rules.

   The elevated part runs in a hidden window and passes its error back, so a failure prints the real reason.
4. Put both devices on the same subnet with the Windows network profile set to **Private**. Open `%ProgramFiles%\OpenCam\OpenCam.exe` as the Windows account that will join the meeting. If Windows picked the wrong adapter, pass `--ip <Windows LAN IPv4>`.
5. The first time, download `OpenCam-Trust.mobileconfig` from **First time? Install the certificate** and install and trust it on the iPhone (README has the steps). Scan the QR code, tap **Start streaming**, and allow the camera. The camera appears as **OpenCam (Windows Virtual Camera)**.

Closing the OpenCam window removes the camera. `Install-OpenCam.cmd -Uninstall` removes the app, the COM registration and the firewall rule. The iPhone profile is removed on the phone.

## Code map and data flow

| File | Role |
| --- | --- |
| [app/Program.cs](../app/Program.cs) | WinForms window (940×700) hosting WebView2. Navigation is locked to the local desktop page. |
| [app/Receiver.cs](../app/Receiver.cs) | Kestrel on `127.0.0.1:8764` (Windows page) and HTTPS on the LAN address at TCP 8765 (phone page). Token-checked pairing, quality and frame endpoints. Starts the hidden `OpenCam.CameraHost.exe` and stops when it exits. |
| [app/Pairing.cs](../app/Pairing.cs) | Per-launch random tokens for the desktop and phone, plus the current offer and answer. A new phone offer replaces the current session. |
| [app/LocalHttps.cs](../app/LocalHttps.cs) | Local CA (private key in the user's Personal certificate store, not exportable) and a 14-day per-launch server certificate for the LAN IP with an empty subject. The CA has critical name constraints that permit only private IPv4 ranges (10/8, 172.16/12, 192.168/16, 100.64/10) plus the reserved `invalid` DNS name, and exclude all IPv6, so it cannot vouch for websites. An older unconstrained root is replaced on launch and its key deleted. Writes `OpenCam-Trust.mobileconfig` to `%LOCALAPPDATA%\OpenCam`. |
| [app/Quality.cs](../app/Quality.cs) | The only place quality is defined: presets 720p30 (4 Mbps), 1080p30 (8 Mbps, default) and 1080p60 (12 Mbps), and `FrameSizes`, the sizes the camera accepts from the pages. `/desktop/quality` and `/phone/quality` send both to the pages, which keep no copy. The choice is saved in `%LOCALAPPDATA%\OpenCam\settings.json`. To add a preset, add it here and make sure `camera/Camera.h` offers that format; a test fails if it doesn't. |
| [app/wwwroot/phone.js](../app/wwwroot/phone.js) | iPhone page. Captures video only and sends a WebRTC offer. Polls `/phone/quality` every 2 s, reopens the camera when the quality changes, and raises the sender's `maxBitrate` and `maxFramerate`. For 60 fps it tries the chosen size with `frameRate.min` 60, then each smaller accepted size, then `exact` 60, and finally falls back to 30. Also handles the front/back switch, the screen wake lock, and a readout of the camera's settings and the outbound stats. |
| [app/wwwroot/video.js](../app/wwwroot/video.js) | Video helpers shared by both pages, with no DOM access so tests can import them: RGB→NV12 and I420→NV12 conversion, the list of camera modes to try, and the loop that opens the first mode reaching the chosen frame rate. |
| [app/wwwroot/desktop.js](../app/wwwroot/desktop.js) | Windows page. Answers the offer and reads frames with `MediaStreamTrackProcessor`. When a frame is NV12 or I420 at a size the camera accepts, it uses `VideoFrame.copyTo`; otherwise it draws to a canvas, letterboxes to 16:9 and converts RGB to NV12 in JS. Frames already at an accepted size pass through unscaled. One upload stays in flight while the next frame is prepared. Shows the quality picker and an `in / out` fps badge from `getStats`. |
| [app/CameraPipe.cs](../app/CameraPipe.cs) | Named pipe server (`OpenCam.Video.<CLSID>`), readable by LocalService and LocalSystem and denied to network logons. Each frame is an 8-byte header (`NV12` magic, width, height) plus pixels, written as soon as it's published. Frames expire after 1 s. |
| [camera/OpenCamSource.cpp](../camera/OpenCamSource.cpp) | Frame Server COM media source. Offers 1080p and 720p at 30 or 60 fps plus 360p30, and reads the format the app selected at stream start. Reads the newest pipe frame, scales it bilinearly to that format, and paces samples with a high-resolution waitable timer on a fixed schedule. Shows moving colour bars when no frame arrived in the last second. |
| [camera/OpenCam.cpp](../camera/OpenCam.cpp) | Camera host: registers the session-lifetime virtual camera for the current user. Diagnostics: `--self-test`, `--verify-session`, `--check` and `--measure`. |
| [Install-OpenCam.ps1](../Install-OpenCam.ps1), [Build-OpenCam.cmd](../Build-OpenCam.cmd), [app/OpenCam.csproj](../app/OpenCam.csproj) | Setup and build (see above). The csproj copies `WebView2Loader.dll` after every publish, because single-file publish drops it on repeat publishes. |

## Tests

`Test-OpenCam.cmd` runs everything; it needs the .NET 10 SDK and Node.js 22 or later.
- [tests/OpenCam.Tests](../tests/OpenCam.Tests): 51 xUnit tests. They cover quality presets, frame sizes and the saved setting, pairing rules, the CA name constraints (Windows chain validation against private, public, IPv6 and DNS names), and pipe framing on a private pipe name. `ProtocolConsistencyTests` fail when the pipe name, frame magic, camera formats, CLSID or firewall port drift between C#, `camera/Camera.h` and `Install-OpenCam.ps1`.
- [tests/web](../tests/web): 18 `node:test` tests for `video.js`.
- [tests/setup](../tests/setup): 5 plain PowerShell tests. They load only the functions from `Install-OpenCam.ps1` and exercise its file handling in temporary folders, including replacing a DLL that the test itself has loaded.
- The native `--self-test`, which the script skips while OpenCam is open.

The app exposes internals to the test project (`InternalsVisibleTo`). `CameraPipe` and `QualitySetting` have internal constructors that take a pipe name or settings path, so tests never touch the real pipe or the user's settings. `Receiver.RunAsync` isn't covered yet, because it binds fixed ports and starts the camera host; that comes with splitting it up.

## Lessons from this round

- **Timer resolution.** `std::this_thread::sleep_until` rounds to Windows' 15.6 ms tick. That capped the camera at 21 fps for 30 and 32 fps for 60. The DLL now uses `CREATE_WAITABLE_TIMER_HIGH_RESOLUTION`.
- **iOS frame rate.** With `frameRate.ideal` 60, iOS Safari/Chrome keeps 1080p at 30 fps even when `getCapabilities()` reports a max of 60. On the user's iPhone, 60 fps only came with 720p, which is why the 1080p60 setting falls back to 720p60. The Windows camera upscales it.
- **Frame Server holds the DLL.** `DllCanUnloadNow` returns `S_FALSE`, so Frame Server keeps the DLL loaded. Without stopping the service, an update can leave the old DLL running against a new pipe protocol, which garbles the video.
- **WebView2 loader.** Repeat single-file publishes delete `WebView2Loader.dll`. If setup says "Run Build-OpenCam.cmd before installing", check that file first.
- **Self-test and OpenCam can't run together.** `--self-test` creates the pipe itself, so close OpenCam first. `--measure` is the opposite: run it while OpenCam is streaming.

## Verification at handover

- **Real iPhone, current build (installed).** The user streamed with **1080p · 60** and confirmed 60 fps on the phone readout. Measured on the live Windows camera with `--measure`: 60.0 samples/s at 1080p60 and 720p60, and 30.0 at 1080p30. About 51–53 of those 60 are new phone frames, because some frames arrive 30 ms apart over Wi-Fi. The iPhone captured 1280×720 at 60 fps.
- **Certificate change.** After the CA gained name constraints, the iPhone loaded the HTTPS page and streamed again. Nobody explicitly checked whether Safari showed a warning first.
- **Native self-test** (OpenCam closed): all five formats stream changing test video, a 1920×1080 pipe frame is scaled correctly to 1080p, 720p and 360p, and every format reaches at least 90% of its frame rate.
- **Pipe:** frames arrive about 1 ms after publish, with throughput of about 390 fps at 1080p.
- **Still outstanding:** select OpenCam in the user's real meeting app (Teams, Zoom or Meet) and check the picture there. That has never been done.

```powershell
.\build\windows-x64\OpenCam.CameraHost.exe --self-test        # OpenCam closed
.\build\windows-x64\OpenCam.CameraHost.exe --verify-session   # OpenCam closed, needs the installed DLL
& "$env:ProgramFiles\OpenCam\OpenCam.CameraHost.exe" --measure # while streaming
```

Reading the symptoms:
- **Moving colour bars:** the camera works but no phone frame arrived in the last second.
- **Fewer fps than expected:** compare the iPhone line (`Camera … fps`), the Windows badge (`in` / `out`) and `--measure` to find which stage drops frames.
- **Window never gets video:** check the current QR, the trusted iPhone profile, camera permission, the selected LAN address and the **Private** firewall profile.
- **Windows can't list the camera:** start with `--verify-session` and the COM registration in `Install-OpenCam.ps1`.

## Known gaps

- Anyone on the LAN who sees the current QR code can start a session that replaces the active phone. A possible fix is to lock to the first phone until the window is reopened.
- The DLL doesn't check which process serves the pipe, so a local program could feed it fake frames. Low risk, because that program would already be running on the PC.
- Portrait phone video is letterboxed into 16:9. Holding the iPhone sideways fills the frame.
- The commits carry the author's personal email, which is public on GitHub.
