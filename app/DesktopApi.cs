using QRCoder;

sealed record QualityChoice(string Id);

// Endpoints used by the Windows page (desktop.html) in the OpenCam window.
static class DesktopApi
{
    public static void MapDesktopApi(this WebApplication app, ReceiverState state)
    {
        var (pairing, camera, quality, profilePath, phoneUrl) = state;

        app.MapGet("/", () => Results.File(Path.Combine(app.Environment.WebRootPath, "desktop.html"), "text/html"));

        app.MapGet("/desktop/profile", () =>
            Results.File(profilePath, "application/x-apple-aspen-config", Path.GetFileName(profilePath)));

        app.MapGet("/desktop/qr", () =>
        {
            using var generator = new QRCodeGenerator();
            using var data = generator.CreateQrCode(phoneUrl, QRCodeGenerator.ECCLevel.M);
            using var qr = new PngByteQRCode(data);
            return Results.File(qr.GetGraphic(8), "image/png");
        });

        // WebRTC signalling: the page polls for the phone's offer and posts its answer.
        app.MapGet("/desktop/offer", () => Results.Json(new { offer = pairing.GetOffer() }));
        app.MapPost("/desktop/answer", (Description answer) => pairing.SetAnswer(answer) ? Results.Ok() : Results.Conflict());

        app.MapGet("/desktop/quality", () => Results.Json(new
        {
            current = quality.Current.Id,
            options = Quality.All.Select(option => new { id = option.Id, label = option.Label, width = option.Width, height = option.Height }),
            frameSizes = Quality.FrameSizesForPages,
        }));
        app.MapPost("/desktop/quality", (QualityChoice choice) =>
        {
            if (Quality.Find(choice.Id) is not { } chosen) return Results.BadRequest();
            quality.Set(chosen);
            return Results.Ok();
        });

        // One NV12 frame per request, at a size the camera accepts.
        app.MapPost("/desktop/frame/{id}", async (Guid id, int w, int h, HttpRequest request, CancellationToken cancellation) =>
        {
            if (!Quality.IsFrameSize(w, h) || request.ContentLength != w * h * 3 / 2) return Results.BadRequest();
            byte[] pixels = GC.AllocateUninitializedArray<byte>(w * h * 3 / 2);
            await request.Body.ReadExactlyAsync(pixels, cancellation);
            return pairing.Publish(id, pixels, w, h, camera) ? Results.Ok() : Results.Conflict();
        });

        app.MapPost("/desktop/stop", (IHostApplicationLifetime lifetime) =>
        {
            lifetime.StopApplication();
            return Results.Ok();
        });
    }
}
