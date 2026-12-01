// Endpoints used by the iPhone page (phone.html) over HTTPS on the LAN.
static class PhoneApi
{
    public static void MapPhoneApi(this WebApplication app, ReceiverState state)
    {
        var (pairing, camera, quality, _, _) = state;

        app.MapGet("/phone", () => Results.File(Path.Combine(app.Environment.WebRootPath, "phone.html"), "text/html"));

        // WebRTC signalling: a new offer replaces the current session; the phone polls for the answer.
        app.MapPost("/phone/offer", (Description offer) =>
        {
            if (!Pairing.Valid(offer)) return Results.BadRequest();
            pairing.Reset(offer, camera);
            return Results.Ok();
        });
        app.MapGet("/phone/answer/{id}", (Guid id) => Results.Json(new { answer = pairing.GetAnswer(id) }));
        app.MapPost("/phone/stop/{id}", (Guid id) =>
        {
            pairing.Stop(id, camera);
            return Results.Ok();
        });

        // The phone polls this while streaming and switches camera mode and bitrate when it changes.
        app.MapGet("/phone/quality", () =>
        {
            var current = quality.Current;
            return Results.Json(new
            {
                id = current.Id,
                width = current.Width,
                height = current.Height,
                fps = current.FramesPerSecond,
                bitrate = current.Bitrate,
                frameSizes = Quality.FrameSizesForPages,
            });
        });
    }
}
