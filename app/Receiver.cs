using System.Net;

// Everything the endpoints need for one OpenCam launch.
sealed record ReceiverState(Pairing Pairing, CameraPipe Camera, QualitySetting Quality, string ProfilePath, string PhoneUrl);

// Runs OpenCam's local web server and the camera host for as long as the OpenCam window is open.
static class Receiver
{
    const int DesktopPort = 8764;
    // Must match the firewall rule in Install-OpenCam.ps1.
    internal const int PhonePort = 8765;

    // Starts everything, calls ready with the Windows page's address, and returns when OpenCam
    // should close: the exit code is non-zero when the camera host stopped on its own.
    public static async Task<int> RunAsync(string[] args, Action<Uri> ready, CancellationToken stopping = default)
    {
        IPAddress address = NetworkAddress.Choose(args);
        using var https = new LocalHttps(address);
        var pairing = new Pairing();
        string desktopUrl = $"http://127.0.0.1:{DesktopPort}/#{pairing.DesktopToken}";
        string phoneUrl = $"https://{address}:{PhonePort}/phone#{pairing.PhoneToken}";

        var builder = WebApplication.CreateBuilder(new WebApplicationOptions { ContentRootPath = AppContext.BaseDirectory });
        builder.Logging.ClearProviders();
        builder.Logging.AddSimpleConsole();
        builder.Logging.SetMinimumLevel(args.Contains("--trace") ? LogLevel.Debug : LogLevel.Warning);
        builder.Services.AddSingleton<CameraPipe>();
        builder.Services.AddHostedService(services => services.GetRequiredService<CameraPipe>());
        builder.WebHost.ConfigureKestrel(options =>
        {
            options.AddServerHeader = false;
            options.Limits.MaxRequestBodySize = Quality.MaxFrameBytes;
            options.Listen(IPAddress.Loopback, DesktopPort);
            options.Listen(address, PhonePort, listener => listener.UseHttps(https.ServerCertificate));
        });

        await using var app = builder.Build();
        var state = new ReceiverState(pairing, app.Services.GetRequiredService<CameraPipe>(), new QualitySetting(), https.ProfilePath, phoneUrl);
        ConfigureApp(app, state, context => context.Connection.LocalPort == DesktopPort);

        await app.StartAsync(stopping);
        using var cameraHost = await CameraHost.StartAsync(stopping);
        ready(new Uri(desktopUrl));
        var shutdown = app.WaitForShutdownAsync(stopping);
        if (await Task.WhenAny(shutdown, cameraHost.Exited) == shutdown) return 0;
        app.Lifetime.StopApplication();
        await shutdown;
        return cameraHost.ExitCode;
    }

    // The request pipeline: route guard, static pages, then both APIs. Tests call this with an in-memory server.
    internal static void ConfigureApp(WebApplication app, ReceiverState state, Func<HttpContext, bool> isDesktopConnection)
    {
        app.UseRouteGuard(state.Pairing, isDesktopConnection);
        app.UseStaticFiles();
        app.MapDesktopApi(state);
        app.MapPhoneApi(state);
    }
}
