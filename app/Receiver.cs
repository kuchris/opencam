using System.Diagnostics;
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using QRCoder;

sealed record QualityChoice(string Id);

static class Receiver
{
    const int desktopPort = 8764;
    // Must match the firewall rule in Install-OpenCam.ps1.
    internal const int PhonePort = 8765;

    public static async Task<int> RunAsync(string[] args, Action<Uri> ready, CancellationToken stopping = default)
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
        string phoneOrigin = $"https://{address}:{PhonePort}";
        string desktopUrl = $"{desktopOrigin}/#{pairing.DesktopToken}";
        string phoneUrl = $"{phoneOrigin}/phone#{pairing.PhoneToken}";
        var builder = WebApplication.CreateBuilder(new WebApplicationOptions { ContentRootPath = AppContext.BaseDirectory });
        builder.Logging.ClearProviders();
        builder.Logging.AddSimpleConsole();
        builder.Logging.SetMinimumLevel(args.Contains("--trace") ? LogLevel.Debug : LogLevel.Warning);
        builder.Services.AddSingleton<CameraPipe>();
        var quality = new QualitySetting();
        builder.Services.AddHostedService(services => services.GetRequiredService<CameraPipe>());
        builder.WebHost.ConfigureKestrel(options =>
        {
            options.AddServerHeader = false;
            options.Limits.MaxRequestBodySize = Quality.MaxFrameBytes;
            options.Listen(IPAddress.Loopback, desktopPort);
            options.Listen(address, PhonePort, listener => listener.UseHttps(https.ServerCertificate));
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
        var frameSizes = Quality.FrameSizes.Select(size => new { width = size.Width, height = size.Height }).ToArray();
        app.MapGet("/desktop/quality", () => Results.Json(new
        {
            current = quality.Current.Id,
            options = Quality.All.Select(option => new { id = option.Id, label = option.Label, width = option.Width, height = option.Height }),
            frameSizes,
        }));
        app.MapPost("/desktop/quality", (QualityChoice choice) =>
        {
            if (Quality.Find(choice.Id) is not { } chosen) return Results.BadRequest();
            quality.Set(chosen);
            return Results.Ok();
        });
        app.MapGet("/phone/quality", () =>
        {
            var current = quality.Current;
            return Results.Json(new { id = current.Id, width = current.Width, height = current.Height, fps = current.FramesPerSecond, bitrate = current.Bitrate, frameSizes });
        });
        app.MapPost("/desktop/frame/{id}", async (Guid id, int w, int h, HttpRequest request, CancellationToken cancellation) =>
        {
            if (!Quality.IsFrameSize(w, h) || request.ContentLength != w * h * 3 / 2) return Results.BadRequest();
            byte[] pixels = GC.AllocateUninitializedArray<byte>(w * h * 3 / 2);
            await request.Body.ReadExactlyAsync(pixels, cancellation);
            return pairing.Publish(id, pixels, w, h, camera) ? Results.Ok() : Results.Conflict();
        });
        app.MapPost("/desktop/stop", (IHostApplicationLifetime lifetime) => { lifetime.StopApplication(); return Results.Ok(); });

        string localCamera = Path.Combine(AppContext.BaseDirectory, "OpenCam.CameraHost.exe");
        if (!File.Exists(localCamera)) throw new FileNotFoundException("The OpenCam camera component is missing. Reinstall OpenCam.", localCamera);
        await app.StartAsync(stopping);
        using var native = Process.Start(new ProcessStartInfo(localCamera)
        {
            RedirectStandardInput = true,
            RedirectStandardOutput = true,
            CreateNoWindow = true,
        }) ?? throw new InvalidOperationException("Windows couldn't start the OpenCam camera component.");
        try
        {
            var banner = await native.StandardOutput.ReadLineAsync(stopping);
            if (banner == null || !banner.StartsWith("OpenCam is running.", StringComparison.Ordinal))
                throw new InvalidOperationException("Couldn't start the virtual camera. Reinstall OpenCam, then check the Windows camera privacy settings.");
            ready(new Uri(desktopUrl));
            var shutdown = app.WaitForShutdownAsync(stopping);
            if (await Task.WhenAny(shutdown, native.WaitForExitAsync()) != shutdown)
            {
                app.Lifetime.StopApplication();
                await shutdown;
                return native.ExitCode;
            }
            return 0;
        }
        finally
        {
            if (!native.HasExited)
            {
                native.StandardInput.Close();
                if (!native.WaitForExit(4000)) native.Kill();
            }
        }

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
