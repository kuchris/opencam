using System.Net.Http.Headers;
using System.Text;
using System.Text.Json;
using Microsoft.AspNetCore.Builder;
using Microsoft.AspNetCore.Hosting;
using Microsoft.AspNetCore.TestHost;
using Xunit;

// Runs OpenCam's real request pipeline (Receiver.ConfigureApp) on an in-memory server.
// In the app the route guard tells the pages apart by local port; here each request names its port in a header.
public sealed class ReceiverEndpointTests : IAsyncLifetime
{
    const string PortHeader = "X-Test-Port";
    readonly string directory = Directory.CreateTempSubdirectory("opencam-receiver-").FullName;
    WebApplication app = null!;
    ReceiverState state = null!;
    HttpClient client = null!;

    public async Task InitializeAsync()
    {
        var builder = WebApplication.CreateBuilder(new WebApplicationOptions
        {
            ContentRootPath = Path.Combine(RepositoryRoot(), "app"),
        });
        builder.WebHost.UseTestServer();
        app = builder.Build();
        string profile = Path.Combine(directory, "OpenCam-Trust.mobileconfig");
        File.WriteAllText(profile, "<plist/>");
        state = new ReceiverState(new Pairing(), new CameraPipe("OpenCam.Tests.Unused." + Guid.NewGuid()),
            new QualitySetting(Path.Combine(directory, "settings.json")), profile, "https://192.168.1.2:8765/phone#token");
        Receiver.ConfigureApp(app, state, context => context.Request.Headers[PortHeader] == "desktop");
        await app.StartAsync();
        client = app.GetTestClient();
    }

    public async Task DisposeAsync()
    {
        client.Dispose();
        await app.DisposeAsync();
        Directory.Delete(directory, recursive: true);
    }

    static string RepositoryRoot()
    {
        for (var directory = new DirectoryInfo(AppContext.BaseDirectory); directory != null; directory = directory.Parent)
            if (File.Exists(Path.Combine(directory.FullName, "app", "wwwroot", "desktop.html"))) return directory.FullName;
        throw new DirectoryNotFoundException("Couldn't find the repository root.");
    }

    enum Port { Desktop, Phone }

    async Task<(int Status, string Body, HttpResponseMessage Response)> Send(Port port, string method, string path,
        string? token = null, string? json = null, byte[]? bytes = null)
    {
        using var request = new HttpRequestMessage(new HttpMethod(method), path);
        request.Headers.Add(PortHeader, port == Port.Desktop ? "desktop" : "phone");
        if (token != null) request.Headers.Add(RouteGuard.TokenHeader, token);
        if (json != null) request.Content = new StringContent(json, Encoding.UTF8, "application/json");
        else if (bytes != null)
        {
            request.Content = new ByteArrayContent(bytes);
            request.Content.Headers.ContentType = new MediaTypeHeaderValue("application/octet-stream");
        }
        var response = await client.SendAsync(request);
        return ((int)response.StatusCode, await response.Content.ReadAsStringAsync(), response);
    }

    string DesktopToken => state.Pairing.DesktopToken;
    string PhoneToken => state.Pairing.PhoneToken;

    [Fact]
    public async Task EachPortServesOnlyItsOwnPage()
    {
        var desktopPage = await Send(Port.Desktop, "GET", "/");
        Assert.Equal(200, desktopPage.Status);
        Assert.Contains("Video quality", desktopPage.Body);
        Assert.Equal(404, (await Send(Port.Phone, "GET", "/")).Status);
        Assert.Equal(404, (await Send(Port.Phone, "GET", "/desktop.js")).Status);

        var phonePage = await Send(Port.Phone, "GET", "/phone");
        Assert.Equal(200, phonePage.Status);
        Assert.Contains("Start streaming", phonePage.Body);
        Assert.Equal(404, (await Send(Port.Desktop, "GET", "/phone")).Status);
        Assert.Equal(404, (await Send(Port.Desktop, "GET", "/phone.js")).Status);
    }

    [Theory]
    [InlineData("/common.js")]
    [InlineData("/video.js")]
    [InlineData("/styles.css")]
    public async Task SharedFilesAreServedOnBothPorts(string path)
    {
        Assert.Equal(200, (await Send(Port.Desktop, "GET", path)).Status);
        Assert.Equal(200, (await Send(Port.Phone, "GET", path)).Status);
    }

    [Fact]
    public async Task ResponsesCarrySecurityHeaders()
    {
        var response = (await Send(Port.Phone, "GET", "/phone")).Response;
        string Header(string name) => string.Join(",", response.Headers.TryGetValues(name, out var values) ? values : []);
        Assert.Equal("no-store", response.Headers.CacheControl?.ToString());
        Assert.Contains("default-src 'self'", Header("Content-Security-Policy"));
        Assert.Equal("no-referrer", Header("Referrer-Policy"));
        Assert.Equal("camera=(self), microphone=()", Header("Permissions-Policy"));
    }

    [Fact]
    public async Task ApisNeedTheirOwnToken()
    {
        Assert.Equal(403, (await Send(Port.Desktop, "GET", "/desktop/quality")).Status);
        Assert.Equal(403, (await Send(Port.Desktop, "GET", "/desktop/quality", PhoneToken)).Status);
        Assert.Equal(200, (await Send(Port.Desktop, "GET", "/desktop/quality", DesktopToken)).Status);

        Assert.Equal(403, (await Send(Port.Phone, "GET", "/phone/quality")).Status);
        Assert.Equal(403, (await Send(Port.Phone, "GET", "/phone/quality", DesktopToken)).Status);
        Assert.Equal(200, (await Send(Port.Phone, "GET", "/phone/quality", PhoneToken)).Status);
    }

    [Fact]
    public async Task DesktopApiIsNotReachableFromThePhonePort() =>
        Assert.Equal(404, (await Send(Port.Phone, "GET", "/desktop/quality", DesktopToken)).Status);

    [Fact]
    public async Task QualityEndpointsDescribeTheChoiceAndSizes()
    {
        using var desktop = JsonDocument.Parse((await Send(Port.Desktop, "GET", "/desktop/quality", DesktopToken)).Body);
        Assert.Equal("1080p30", desktop.RootElement.GetProperty("current").GetString());
        Assert.Equal(Quality.All.Length, desktop.RootElement.GetProperty("options").GetArrayLength());
        Assert.Equal(1920, desktop.RootElement.GetProperty("frameSizes")[0].GetProperty("width").GetInt32());

        using var phone = JsonDocument.Parse((await Send(Port.Phone, "GET", "/phone/quality", PhoneToken)).Body);
        Assert.Equal(30, phone.RootElement.GetProperty("fps").GetInt32());
        Assert.True(phone.RootElement.GetProperty("bitrate").GetInt32() > 0);
        Assert.Equal(Quality.FrameSizes.Count, phone.RootElement.GetProperty("frameSizes").GetArrayLength());
    }

    [Fact]
    public async Task ChoosingAQualityIsSavedAndReachesThePhone()
    {
        Assert.Equal(400, (await Send(Port.Desktop, "POST", "/desktop/quality", DesktopToken, """{"id":"8k240"}""")).Status);
        Assert.Equal(200, (await Send(Port.Desktop, "POST", "/desktop/quality", DesktopToken, """{"id":"1080p60"}""")).Status);
        Assert.Equal("1080p60", state.Quality.Current.Id);
        using var phone = JsonDocument.Parse((await Send(Port.Phone, "GET", "/phone/quality", PhoneToken)).Body);
        Assert.Equal(60, phone.RootElement.GetProperty("fps").GetInt32());
    }

    [Fact]
    public async Task SignallingPassesOfferAndAnswerBetweenThePages()
    {
        var id = Guid.NewGuid();
        Assert.Equal(400, (await Send(Port.Phone, "POST", "/phone/offer", PhoneToken, $$"""{"id":"{{id}}","sdp":""}""")).Status);
        Assert.Equal(200, (await Send(Port.Phone, "POST", "/phone/offer", PhoneToken, $$"""{"id":"{{id}}","sdp":"v=0 offer"}""")).Status);

        using var offer = JsonDocument.Parse((await Send(Port.Desktop, "GET", "/desktop/offer", DesktopToken)).Body);
        Assert.Equal("v=0 offer", offer.RootElement.GetProperty("offer").GetProperty("sdp").GetString());

        Assert.Equal(409, (await Send(Port.Desktop, "POST", "/desktop/answer", DesktopToken, $$"""{"id":"{{Guid.NewGuid()}}","sdp":"v=0 answer"}""")).Status);
        Assert.Equal(200, (await Send(Port.Desktop, "POST", "/desktop/answer", DesktopToken, $$"""{"id":"{{id}}","sdp":"v=0 answer"}""")).Status);

        using var answer = JsonDocument.Parse((await Send(Port.Phone, "GET", $"/phone/answer/{id}", PhoneToken)).Body);
        Assert.Equal("v=0 answer", answer.RootElement.GetProperty("answer").GetProperty("sdp").GetString());

        Assert.Equal(200, (await Send(Port.Phone, "POST", $"/phone/stop/{id}", PhoneToken, "{}")).Status);
        using var cleared = JsonDocument.Parse((await Send(Port.Desktop, "GET", "/desktop/offer", DesktopToken)).Body);
        Assert.Equal(JsonValueKind.Null, cleared.RootElement.GetProperty("offer").ValueKind);
    }

    [Fact]
    public async Task FramesMustHaveAnAcceptedSizeAndAnAnsweredSession()
    {
        var id = Guid.NewGuid();
        var frame720 = new byte[1280 * 720 * 3 / 2];
        Assert.Equal(400, (await Send(Port.Desktop, "POST", $"/desktop/frame/{id}?w=640&h=360", DesktopToken, bytes: new byte[640 * 360 * 3 / 2])).Status);
        Assert.Equal(400, (await Send(Port.Desktop, "POST", $"/desktop/frame/{id}?w=1280&h=720", DesktopToken, bytes: new byte[100])).Status);
        Assert.Equal(409, (await Send(Port.Desktop, "POST", $"/desktop/frame/{id}?w=1280&h=720", DesktopToken, bytes: frame720)).Status);

        await Send(Port.Phone, "POST", "/phone/offer", PhoneToken, $$"""{"id":"{{id}}","sdp":"v=0 offer"}""");
        await Send(Port.Desktop, "POST", "/desktop/answer", DesktopToken, $$"""{"id":"{{id}}","sdp":"v=0 answer"}""");
        Assert.Equal(200, (await Send(Port.Desktop, "POST", $"/desktop/frame/{id}?w=1280&h=720", DesktopToken, bytes: frame720)).Status);
    }

    [Fact]
    public async Task ServesThePairingCodeAndProfile()
    {
        var qr = await Send(Port.Desktop, "GET", "/desktop/qr", DesktopToken);
        Assert.Equal(200, qr.Status);
        Assert.Equal("image/png", qr.Response.Content.Headers.ContentType?.MediaType);

        var profile = await Send(Port.Desktop, "GET", "/desktop/profile", DesktopToken);
        Assert.Equal(200, profile.Status);
        Assert.Equal("<plist/>", profile.Body);
    }
}
