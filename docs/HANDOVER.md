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

The iPhone page sends video over WebRTC to the Windows page in the OpenCam window. The Windows page uploads each frame as NV12 to `OpenCam.exe`, which passes it through a named pipe to `OpenCamSource.dll`. Windows Camera Frame Server loads that DLL for meeting apps.

**Windows app (`app/`, OpenCam.exe)**

| File | Role |
| --- | --- |
| [Program.cs](../app/Program.cs) | WinForms window (940×700) hosting WebView2. Navigation is locked to the local desktop page. |
| [Receiver.cs](../app/Receiver.cs) | Wires one launch together: Kestrel on `127.0.0.1:8764` (Windows page) and HTTPS on the LAN address at TCP 8765 (`PhonePort`, iPhone page), then the camera host. `ConfigureApp` builds the request pipeline; tests call it with an in-memory server. |
| [RouteGuard.cs](../app/RouteGuard.cs) | Serves each page only on its own port, checks the per-launch `X-OpenCam-Token` for each API, and sets the security headers (CSP, no-store, no referrer, camera-only permissions). |
| [DesktopApi.cs](../app/DesktopApi.cs), [PhoneApi.cs](../app/PhoneApi.cs) | The endpoints for each page: signalling (offer, answer, stop), quality, frame upload, QR code and profile download. `ReceiverState` carries what they need. |
| [CameraHost.cs](../app/CameraHost.cs) | Starts the hidden `OpenCam.CameraHost.exe`, waits for its `OpenCam is running.` line, and stops it by closing its standard input. |
| [NetworkAddress.cs](../app/NetworkAddress.cs) | Uses `--ip` if given, otherwise the first Ethernet or Wi-Fi IPv4 address with a gateway. |
| [Pairing.cs](../app/Pairing.cs) | Per-launch random tokens for the desktop and phone, plus the current offer and answer. A new phone offer replaces the current session. |
| [LocalHttps.cs](../app/LocalHttps.cs) | Local CA (private key in the user's Personal certificate store, not exportable) and a 14-day per-launch server certificate for the LAN IP with an empty subject. The CA has critical name constraints that permit only private IPv4 ranges (10/8, 172.16/12, 192.168/16, 100.64/10) plus the reserved `invalid` DNS name, and exclude all IPv6, so it cannot vouch for websites. An older unconstrained root is replaced on launch and its key deleted. Writes `OpenCam-Trust.mobileconfig` to `%LOCALAPPDATA%\OpenCam`. |
| [Quality.cs](../app/Quality.cs) | The only place quality is defined: presets 720p30 (4 Mbps), 1080p30 (8 Mbps, default) and 1080p60 (12 Mbps), and `FrameSizes`, the sizes the camera accepts from the pages. `/desktop/quality` and `/phone/quality` send both to the pages, which keep no copy. The choice is saved in `%LOCALAPPDATA%\OpenCam\settings.json`. To add a preset, add it here and make sure `camera/Camera.h` offers that format; a test fails if it doesn't. |
| [CameraPipe.cs](../app/CameraPipe.cs) | Named pipe server (`OpenCam.Video.<CLSID>`), readable by LocalService and LocalSystem and denied to network logons. Each frame is an 8-byte header (`NV12` magic, width, height) plus pixels, written as soon as it's published. Frames expire after 1 s. |

**Pages (`app/wwwroot/`)**

| File | Role |
| --- | --- |
| [phone.js](../app/wwwroot/phone.js) | iPhone page: session, signalling and camera switching. Polls `/phone/quality` every 2 s, reopens the camera when the quality changes, and raises the sender's `maxBitrate` and `maxFramerate`. |
| [desktop.js](../app/wwwroot/desktop.js) | Windows page: polls for the iPhone's offer, answers it, reads frames with `MediaStreamTrackProcessor`, and uploads them with one upload in flight while the next is prepared. |
| [video.js](../app/wwwroot/video.js) | Pure helpers: RGB→NV12 and I420→NV12 conversion; `chooseFrameSize`, which passes frames already at an accepted size through unscaled; and the 60 fps camera-mode search (the chosen size with `frameRate.min` 60, then each smaller accepted size, then `exact` 60, then 30). |
| [frame-converter.js](../app/wwwroot/frame-converter.js) | Turns a decoded `VideoFrame` into NV12: `copyTo` for NV12 or I420 frames at the right size, otherwise a canvas letterboxed to 16:9 and converted in JS. |
| [stats.js](../app/wwwroot/stats.js) | Pure: finds WebRTC stats and formats the Windows `in / out` badge and the iPhone camera/sending line. |
| [quality-picker.js](../app/wwwroot/quality-picker.js), [wake-lock.js](../app/wwwroot/wake-lock.js) | The Video quality buttons, and the iPhone screen wake lock, which is requested again when the page is shown. |

**Camera (`camera/`)**

| File | Role |
| --- | --- |
| [Camera.h](../camera/Camera.h) | Shared constants: CLSID, camera formats (1080p and 720p at 30 or 60 fps, plus 360p30), pipe name and frame header. Tests compare these with the C# copies. |
| [OpenCamSource.cpp](../camera/OpenCamSource.cpp) | DLL entry points and the `IMFActivate` object Frame Server uses to create the source. |
| [MediaSource.cpp](../camera/MediaSource.cpp) | The Media Foundation source and stream. Offers every format, reads the one the app selected at stream start, and paces samples with a high-resolution waitable timer on a fixed schedule. |
| [PhoneFrames.cpp](../camera/PhoneFrames.cpp) | Reads the newest frame from the pipe, dropping older queued ones; reports nothing after a second without frames. |
| [Nv12.cpp](../camera/Nv12.cpp) | Bilinear NV12 scaling to the selected format, and the moving colour bars shown when no frame arrives. |
| [OpenCam.cpp](../camera/OpenCam.cpp) | Camera host: registers the session-lifetime virtual camera for the current user while OpenCam.exe runs it. |
| [Diagnostics.cpp](../camera/Diagnostics.cpp) | `--self-test`, `--check` and `--measure`, plus the fake phone the self-test uses. `--verify-session` is in OpenCam.cpp. |

**Scripts:** [Install-OpenCam.ps1](../Install-OpenCam.ps1) and [Build-OpenCam.cmd](../Build-OpenCam.cmd) (see above). [app/OpenCam.csproj](../app/OpenCam.csproj) copies `WebView2Loader.dll` after every publish, because single-file publish drops it on repeat publishes.

## Tests

`Test-OpenCam.cmd` runs everything; it needs the .NET 10 SDK and Node.js 22 or later.
- [tests/OpenCam.Tests](../tests/OpenCam.Tests): 63 xUnit tests.
  - Quality presets, frame sizes and the saved setting.
  - Pairing rules.
  - The CA name constraints, checked by Windows chain validation against private, public, IPv6 and DNS names.
  - Pipe framing on a private pipe name.
  - `ReceiverEndpointTests` runs the real request pipeline on ASP.NET Core's in-memory `TestServer`: port separation, tokens, security headers, quality, signalling, frame validation, QR code and profile.
  - `ProtocolConsistencyTests` fail when the pipe name, frame magic, camera formats, CLSID or firewall port drift between C#, `camera/Camera.h` and `Install-OpenCam.ps1`.
- [tests/web](../tests/web): 32 `node:test` tests for `video.js` and `stats.js`.
- [tests/setup](../tests/setup): 5 plain PowerShell tests. They load only the functions from `Install-OpenCam.ps1` and exercise its file handling in temporary folders, including replacing a DLL that the test itself has loaded.
- The native `--self-test`, which the script skips while OpenCam is open.

The app exposes internals to the test project (`InternalsVisibleTo`). `CameraPipe` and `QualitySetting` have internal constructors that take a pipe name or settings path, so tests never touch the real pipe or the user's settings. The parts that need a real browser (`frame-converter.js` and the page wiring) or real hardware (`CameraHost`, `NetworkAddress`) are checked by hand.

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
