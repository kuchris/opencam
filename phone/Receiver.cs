using System.Diagnostics;
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using QRCoder;

sealed record ReceiverSession(Uri Desktop, string Phone);

static class Receiver
{
    const int desktopPort = 8764;
    const int phonePort = 8765;
    const string cameraMutex = "Local\\OpenCam-A0DD165D-43A5-4A9B-934A-0E411FFB5555";

    public static async Task<int> RunAsync(string[] args, Action<ReceiverSession> ready, CancellationToken stopping = default)
    {
        int ipOption = Array.IndexOf(args, "--ip");
        IPAddress address = ipOption >= 0 && ipOption + 1 < args.Length
            ? IPAddress.Parse(args[ipOption + 1])
            : FindNetworkAddress();
        if (address.AddressFamily != AddressFamily.InterNetwork || IPAddress.IsLoopback(address))
            throw new InvalidOperationException("Choose the Windows PC's LAN IPv4 address with --ip.");

        using var https = new LocalHttps(address);
        var pairing = new Pairing();
        string desktopOrigin = $"http://127.0.0.1:{desktopPort}";
        string phoneOrigin = $"https://{address}:{phonePort}";
        string desktopUrl = $"{desktopOrigin}/#{pairing.DesktopToken}";
        string phoneUrl = $"{phoneOrigin}/phone#{pairing.PhoneToken}";
        var builder = WebApplication.CreateBuilder(new WebApplicationOptions { ContentRootPath = AppContext.BaseDirectory });
        builder.Logging.ClearProviders();
        builder.Logging.AddSimpleConsole();
        builder.Logging.SetMinimumLevel(args.Contains("--trace") ? LogLevel.Debug : LogLevel.Warning);
        builder.Services.AddSingleton<CameraPipe>();
        builder.Services.AddHostedService(services => services.GetRequiredService<CameraPipe>());
        builder.WebHost.ConfigureKestrel(options =>
        {
            options.AddServerHeader = false;
            options.Limits.MaxRequestBodySize = CameraPipe.FrameSize;
            options.Listen(IPAddress.Loopback, desktopPort);
            options.Listen(address, phonePort, listener => listener.UseHttps(https.ServerCertificate));
        });

        await using var app = builder.Build();
        var camera = app.Services.GetRequiredService<CameraPipe>();
        app.Use(async (context, next) =>
        {
            bool desktop = context.Connection.LocalPort == desktopPort;
            string route = context.Request.Path.Value ?? "";
            bool desktopRoute = route is "/" or "/desktop.html" or "/desktop.js" || route.StartsWith("/desktop/", StringComparison.OrdinalIgnoreCase);
            bool phoneRoute = route is "/phone" or "/phone.html" or "/phone.js" || route.StartsWith("/phone/", StringComparison.OrdinalIgnoreCase);
            if ((desktop && phoneRoute) || (!desktop && desktopRoute))
            {
                context.Response.StatusCode = StatusCodes.Status404NotFound;
                return;
            }
            if (route.StartsWith(desktop ? "/desktop/" : "/phone/", StringComparison.OrdinalIgnoreCase))
            {
                string token = context.Request.Headers["X-OpenCam-Token"].ToString();
                if (token != (desktop ? pairing.DesktopToken : pairing.PhoneToken))
                {
                    context.Response.StatusCode = StatusCodes.Status403Forbidden;
                    return;
                }
            }
            context.Response.Headers.CacheControl = "no-store";
            context.Response.Headers["Content-Security-Policy"] = "default-src 'self'; img-src 'self' blob:; frame-ancestors 'none'; object-src 'none'; base-uri 'none'";
            context.Response.Headers["Referrer-Policy"] = "no-referrer";
            context.Response.Headers["Permissions-Policy"] = "camera=(self), microphone=()";
            await next();
        });

        app.UseStaticFiles();
        app.MapGet("/", () => Results.File(Path.Combine(app.Environment.WebRootPath, "desktop.html"), "text/html"));
        app.MapGet("/phone", () => Results.File(Path.Combine(app.Environment.WebRootPath, "phone.html"), "text/html"));
        app.MapGet("/desktop/profile", () => Results.File(https.ProfilePath, "application/x-apple-aspen-config", Path.GetFileName(https.ProfilePath)));
        app.MapGet("/desktop/qr", () =>
        {
            using var generator = new QRCodeGenerator();
            using var data = generator.CreateQrCode(phoneUrl, QRCodeGenerator.ECCLevel.M);
            using var qr = new PngByteQRCode(data);
            return Results.File(qr.GetGraphic(8), "image/png");
        });
        app.MapGet("/desktop/offer", () => Results.Json(new { offer = pairing.GetOffer() }));
        app.MapPost("/desktop/answer", (Description answer) => pairing.SetAnswer(answer) ? Results.Ok() : Results.Conflict());
        app.MapGet("/phone/answer/{id}", (Guid id) => Results.Json(new { answer = pairing.GetAnswer(id) }));
        app.MapPost("/phone/offer", (Description offer) =>
        {
            if (!Pairing.Valid(offer)) return Results.BadRequest();
            pairing.Reset(offer, camera);
            return Results.Ok();
        });
        app.MapPost("/phone/stop/{id}", (Guid id) => { pairing.Stop(id, camera); return Results.Ok(); });
        app.MapPost("/desktop/frame/{id}", async (Guid id, HttpRequest request, CancellationToken cancellation) =>
        {
            if (request.ContentLength != CameraPipe.FrameSize) return Results.BadRequest();
            byte[] pixels = GC.AllocateUninitializedArray<byte>(CameraPipe.FrameSize);
            await request.Body.ReadExactlyAsync(pixels, cancellation);
            return pairing.Publish(id, pixels, camera) ? Results.Ok() : Results.Conflict();
        });
        app.MapPost("/desktop/stop", (IHostApplicationLifetime lifetime) => { lifetime.StopApplication(); return Results.Ok(); });

        string localCamera = Path.Combine(AppContext.BaseDirectory, "OpenCam.CameraHost.exe");
        if (!File.Exists(localCamera)) throw new FileNotFoundException("搵唔到 OpenCam 攝影機元件，請重新安裝。", localCamera);
        await app.StartAsync(stopping);
        using var native = CameraIsRunning() ? null :
            Process.Start(new ProcessStartInfo(localCamera)
            {
                RedirectStandardInput = true,
                RedirectStandardOutput = true,
                CreateNoWindow = true,
            }) ?? throw new InvalidOperationException("Windows 未能開啟 OpenCam 攝影機元件。");
        try
        {
            if (native != null)
            {
                var banner = await native.StandardOutput.ReadLineAsync(stopping);
                if (banner == null || !banner.StartsWith("OpenCam is running.", StringComparison.Ordinal))
                    throw new InvalidOperationException("未能啟動虛擬攝影機。請重新安裝 OpenCam，再檢查 Windows 相機權限。");
            }
            ready(new ReceiverSession(new Uri(desktopUrl), phoneUrl));
            var shutdown = app.WaitForShutdownAsync(stopping);
            var cameraClosed = native != null ? native.WaitForExitAsync() : WaitForCameraToClose(app.Lifetime.ApplicationStopping);
            if (await Task.WhenAny(shutdown, cameraClosed) != shutdown)
            {
                app.Lifetime.StopApplication();
                await shutdown;
                return native?.ExitCode ?? 0;
            }
            return 0;
        }
        finally
        {
            if (native is { HasExited: false })
            {
                native.StandardInput.Close();
                if (!native.WaitForExit(4000)) native.Kill();
            }
        }

    }

    static bool CameraIsRunning()
    {
        if (!Mutex.TryOpenExisting(cameraMutex, out var mutex)) return false;
        mutex.Dispose();
        return true;
    }

    static async Task WaitForCameraToClose(CancellationToken stopping)
    {
        using var timer = new PeriodicTimer(TimeSpan.FromMilliseconds(500));
        while (CameraIsRunning() && await timer.WaitForNextTickAsync(stopping)) { }
    }

    static IPAddress FindNetworkAddress()
    {
        var networks = NetworkInterface.GetAllNetworkInterfaces()
            .Where(n => n.OperationalStatus == OperationalStatus.Up &&
                n.NetworkInterfaceType is NetworkInterfaceType.Ethernet or NetworkInterfaceType.Wireless80211);
        foreach (var network in networks)
        {
            var properties = network.GetIPProperties();
            if (!properties.GatewayAddresses.Any(g => g.Address.AddressFamily == AddressFamily.InterNetwork)) continue;
            var candidate = properties.UnicastAddresses.FirstOrDefault(a => a.Address.AddressFamily == AddressFamily.InterNetwork);
            if (candidate != null) return candidate.Address;
        }
        throw new InvalidOperationException("Connect Windows to the local network or specify its IPv4 address with --ip.");
    }
}
