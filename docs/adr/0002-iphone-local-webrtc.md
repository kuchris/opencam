# Stream from the iPhone browser with WebRTC

After scanning the code, the iPhone opens its camera in the browser and sends video over the local network directly to Windows, which hands it to the OpenCam virtual camera. Windows serves the phone pairing page over HTTPS, so the first connection requires installing and trusting that PC's OpenCam certificate on the iPhone.

The first round of real-device testing confirmed that iOS Chrome can pair and stream.

Windows embeds the receiver page in OpenCam's WebView2 window, so pairing and the virtual camera start and stop with the same program. This requires the WebView2 Runtime and keeps pairing, preview, and camera lifetime in one Windows window.
