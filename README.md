# OpenCam

**Use your iPhone as a free webcam on Windows 11, with no app to install on the phone.**

OpenCam shows a QR code on your PC. Scan it with your iPhone, tap **Start streaming**, and your phone's camera appears in Windows as **OpenCam (Windows Virtual Camera)**. Apps that use the Windows camera list, such as the Windows Camera app and meeting apps like Teams, Zoom or Google Meet, can select it like any other webcam.

Video travels directly over your local network. Nothing goes through the cloud, and there is no account, subscription or watermark.

<p align="center">
  <img src="docs/images/windows-live.jpg" alt="OpenCam window on Windows receiving live video from an iPhone" width="640">
</p>

<p align="center">
  <img src="docs/images/iphone-portrait.jpg" alt="OpenCam page on iPhone while streaming" width="200">
  &nbsp;
  <img src="docs/images/iphone-landscape.jpg" alt="OpenCam page on iPhone in landscape" width="420">
</p>

<sub>Screenshots use a simulated camera feed.</sub>

## Features

- **A real Windows camera.** OpenCam registers a native Media Foundation virtual camera, so you don't need a driver or an OBS plugin.
- **Nothing to install on the iPhone.** The phone side is a web page opened from the QR code in Safari or Chrome.
- **One window on Windows.** The pairing code, live preview and camera all live in the OpenCam window. Close it and the camera disappears.
- **Local and private.** Video goes over WebRTC on your LAN, and the pairing page is served over HTTPS with a certificate that is unique to your PC and limited to private IP addresses.
- **Made for meetings.** You can switch between the front and back cameras while streaming, the iPhone screen stays awake, and the page works in portrait and landscape.
- **Up to 1080p at 60 fps.** Pick 720p · 30, 1080p · 30 or 1080p · 60 in the OpenCam window, and the iPhone switches while streaming. The Windows camera offers 1080p, 720p and 360p at 30 or 60 fps, so each meeting app can use the format it prefers.
- **Video only.** Your meeting app keeps using your PC or headset microphone.
- **Test pattern.** When no phone is streaming, the camera shows moving color bars, so you can tell the camera is working.

## Requirements

| | |
| --- | --- |
| **PC** | Windows 11 x64 |
| **Phone** | iPhone with Safari or Chrome (iOS 16.4+ to keep the screen awake) |
| **Network** | PC and iPhone on the same local network; the Windows network profile set to **Private** |
| **Runtime** | [.NET 10 Desktop Runtime](https://dotnet.microsoft.com/download/dotnet/10.0), ASP.NET Core Runtime 10, [Microsoft Edge WebView2 Runtime](https://developer.microsoft.com/microsoft-edge/webview2/) |
| **To build** | Visual Studio 2022 Build Tools (C++ x64), Windows 11 SDK 10.0.22000+, .NET 10 SDK |

## Quick start

```powershell
git clone https://github.com/kuchris/opencam.git
cd opencam
.\Build-OpenCam.cmd
.\Install-OpenCam.cmd
```

`Install-OpenCam.cmd` asks for administrator approval once. It:

- copies the app to `%ProgramFiles%\OpenCam`
- registers the virtual camera's COM media source, which Windows Camera Frame Server needs ([why](docs/adr/0001-media-foundation-virtual-camera.md))
- adds a firewall rule that allows inbound TCP 8765 to OpenCam only, from the local subnet, on Private networks

Then open **`%ProgramFiles%\OpenCam\OpenCam.exe`**.

<p align="center">
  <img src="docs/images/windows-pairing.jpg" alt="OpenCam window showing the pairing QR code" width="560">
</p>

## Using OpenCam

### First time only: trust your PC's certificate

The iPhone page uses HTTPS, which iOS requires for camera access. OpenCam creates a local certificate authority for your PC, so the iPhone needs to trust it once.

1. In the OpenCam window, expand **First time? Install the certificate** and click **Download certificate profile**.
2. Send `OpenCam-Trust.mobileconfig` to your iPhone in a way you trust, for example as an email attachment to yourself.
3. On the iPhone, go to **Settings → Profile Downloaded → Install**.
4. Go to **Settings → General → About → Certificate Trust Settings** and turn on **OpenCam Local Camera**.

Apple's guides: [install a profile](https://support.apple.com/en-us/102400) · [certificate trust settings](https://support.apple.com/en-us/102390)

The certificate only works for private IPv4 addresses (`10.x`, `172.16–31.x`, `192.168.x`, `100.64–127.x`). It can't vouch for any website or public address, so trusting it doesn't put your other browsing at risk.

> **Installed the profile before December 2026?** Earlier versions created a certificate without that restriction. OpenCam now replaces it automatically, so delete the old **OpenCam Local Camera** profile on the iPhone (**Settings → General → VPN & Device Management**) and install the new one.

### Every time

1. Open OpenCam on Windows.
2. Scan the QR code with the iPhone Camera app and open the link in Safari or Chrome.
3. Tap **Start streaming** and allow camera access.
4. In your meeting app, choose **OpenCam (Windows Virtual Camera)**. You can also check it under **Windows Settings → Bluetooth & devices → Cameras**.
5. When you're done, close the OpenCam window.

The QR code is new each time OpenCam starts, so scan it again after reopening.

### Video quality

Choose the quality under **Video quality** in the OpenCam window. OpenCam remembers your choice, and the iPhone switches within about two seconds, even while streaming.

| Setting | Best for |
| --- | --- |
| **720p · 30** | Weaker Wi-Fi or older iPhones |
| **1080p · 30** | The sharpest picture (default) |
| **1080p · 60** | The smoothest motion |

Meeting apps pick their own format from the camera, which offers 1080p and 720p at 30 or 60 fps, plus 360p at 30. OpenCam scales the iPhone's video to whatever the app asks for. Many meeting apps send 30 fps or less to other people, so 60 fps mostly helps recording, streaming and local preview.

**About 1080p · 60:** many iPhones can't capture 1080p at 60 fps through the browser, even when the camera reports a 60 fps maximum. OpenCam then tries 720p at 60 fps and upscales it to 1080p. That gives smoother motion with a bit less detail. If no 60 fps mode works, it stays at 30 fps.

**Checking what you really get:**

- On the **iPhone**, the line under **Stop streaming** shows what the camera captures and what is sent, for example `Camera 1280×720 · 60 fps (max 60) · sending 1280×720 · 60 fps`. If WebRTC is holding it back, the line ends with `(limited by bandwidth)` or `(limited by iPhone CPU)`.
- In the **OpenCam window**, the badge on the preview shows what arrives from the iPhone and what reaches the Windows camera, for example `1280×720 · 60 fps in · 58 fps out`.

## How it works

```mermaid
flowchart LR
    subgraph iPhone
        A[Camera] --> B["Browser page<br/>(phone.js)"]
    end
    subgraph Windows["Windows PC"]
        C["OpenCam.exe<br/>WebView2 window + Kestrel"]
        D["OpenCam.CameraHost.exe"]
        E["OpenCamSource.dll<br/>Media Foundation source"]
        F["Meeting app"]
    end
    B -- "WebRTC video over LAN" --> C
    B -. "HTTPS pairing :8765" .-> C
    C -- "NV12 frames via named pipe" --> E
    D -- "registers virtual camera" --> E
    E -- "Windows Camera Frame Server" --> F
```

1. `OpenCam.exe` starts a local web server and shows the receiver page in a WebView2 window. The phone pairing page is served over HTTPS on port 8765, and the Windows page only on `127.0.0.1:8764`.
2. The iPhone page captures the camera and sends a WebRTC offer. Video then goes peer to peer on the LAN.
3. The Windows page turns each decoded frame into NV12, the camera's pixel format. If the frame is already YUV at a supported size it's copied out directly; otherwise it's drawn to a canvas, letterboxed to 16:9 and converted. Frames go to the media source through a local named pipe, each tagged with its size, as soon as they arrive.
4. `OpenCam.CameraHost.exe` registers a session-lifetime virtual camera for the current user. Windows Camera Frame Server loads `OpenCamSource.dll`, which serves the newest frame scaled to the format the app picked, on a high-resolution timer so 30 and 60 fps stay exact. It shows color bars when no frame is available.

Each launch uses fresh per-session tokens for the phone and the desktop, and the phone token is only valid for that run. More background is in the [architecture decisions](docs/adr/).

## Troubleshooting

| Symptom | What to check |
| --- | --- |
| iPhone says it can't reach Windows | Both devices are on the same network (guest Wi-Fi often isolates devices), the Windows network profile is **Private**, and you scanned the current QR code. |
| The QR code shows the wrong IP address | Start OpenCam with your LAN address: `& "$env:ProgramFiles\OpenCam\OpenCam.exe" --ip 192.168.x.x` |
| Safari warns the connection isn't private | Install the certificate profile and turn on trust for it (see [First time only](#first-time-only-trust-your-pcs-certificate)). |
| The meeting app shows color bars | The camera works but no phone video is arriving. Check the iPhone shows **Streaming** and the OpenCam window shows **Receiving iPhone video**. |
| OpenCam doesn't appear in the camera list | Make sure the OpenCam window is open, then run the diagnostics below. |
| Video is choppy or blurry | Try **720p · 30 fps** in the OpenCam window, move closer to the Wi-Fi router, or connect the PC by Ethernet. The live badge in the OpenCam window shows the actual frame rate. |
| Stuck at 30 fps with **1080p · 60** selected | Stop and start streaming on the iPhone so it picks a camera mode again. If the iPhone line still shows `30 fps`, that camera can't do 60 through the browser. Try the other camera with the switch button on the preview. |
| Video freezes when the iPhone locks | Keep the OpenCam page in front. Keeping the screen awake needs iOS 16.4 or later. |

### Diagnostics

With OpenCam closed, run these from the repository folder:

```powershell
.\build\windows-x64\OpenCam.CameraHost.exe --self-test
.\build\windows-x64\OpenCam.CameraHost.exe --verify-session
```

While the iPhone is streaming, this reports how many samples per second the Windows camera delivers in each format and how many are new phone frames:

```powershell
.\build\windows-x64\OpenCam.CameraHost.exe --measure
```

`--self-test` checks the test pattern in every format, that a phone frame is scaled to each size, and that every format reaches its frame rate. `--verify-session` checks that the camera is absent before starting, readable while running, and gone after closing.

## Running the tests

```powershell
.\Test-OpenCam.cmd
```

This runs four groups of tests:
- **C# tests** (`tests/OpenCam.Tests`, xUnit) for quality presets, pairing, the local certificate's name constraints, pipe framing, and the web server's endpoints, run in memory. They also check that the pipe protocol, camera formats, CLSID and firewall port match across C#, C++ and PowerShell.
- **Web tests** (`tests/web`, Node's built-in runner) for colour conversion, frame sizes, the rate readouts, and how the iPhone page picks a 60 fps camera mode.
- **Setup tests** (`tests/setup`) for how `Install-OpenCam.ps1` copies, replaces and removes files, including a DLL that Windows has loaded. They run in temporary folders and don't need admin rights.
- **Native self-test** of the camera DLL. It's skipped if OpenCam is open or nothing has been built yet.

They need the .NET 10 SDK and Node.js 22 or later.

## Uninstall

Close OpenCam, then run:

```powershell
.\Install-OpenCam.cmd -Uninstall
```

This removes the app, the media source registration and the firewall rule. On the iPhone, remove the profile under **Settings → General → VPN & Device Management**.

## Project layout

```
app/                 OpenCam.exe: WinForms + WebView2 window, web server and APIs, pairing, HTTPS
  wwwroot/           Windows receiver page and iPhone streaming page
camera/              Native C++: Media Foundation media source (OpenCamSource.dll) and camera host
docs/adr/            Architecture decision records
tests/OpenCam.Tests/ C# tests
tests/web/           Tests for the pages' video helpers (app/wwwroot/video.js)
Build-OpenCam.cmd    Builds everything into build\windows-x64
Install-OpenCam.cmd  Installs or uninstalls (needs administrator approval)
Test-OpenCam.cmd     Runs all tests
```

## Limitations

- Windows 11 x64 only, because the virtual camera API was added in Windows 11.
- The output is at most 1920×1080 at 60 fps. Actual quality depends on your iPhone model and Wi-Fi.
- Video only, no audio.
- The iPhone and PC must be on the same local network. Streaming over the internet isn't supported.

## License

[MIT](LICENSE)
