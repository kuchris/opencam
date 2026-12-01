using System.Text.Json;

sealed record Quality(string Id, string Label, int Width, int Height, int FramesPerSecond, int Bitrate)
{
    public static readonly Quality[] All =
    [
        new("720p30", "720p · 30 fps", 1280, 720, 30, 4_000_000),
        new("1080p30", "1080p · 30 fps", 1920, 1080, 30, 8_000_000),
        new("1080p60", "1080p · 60 fps", 1920, 1080, 60, 12_000_000),
    ];

    public static Quality Default => All[1];

    public static Quality? Find(string? id) => All.FirstOrDefault(quality => quality.Id == id);

    // Frame sizes the Windows camera accepts from the pages, largest first. The pages read this list
    // from the server instead of keeping their own copy.
    public static IReadOnlyList<(int Width, int Height)> FrameSizes { get; } = All
        .Select(quality => (quality.Width, quality.Height))
        .Distinct()
        .OrderByDescending(size => size.Width * size.Height)
        .ToArray();

    // FrameSizes as the pages read it: [{ width, height }, ...].
    public static object[] FrameSizesForPages { get; } =
        FrameSizes.Select(size => (object)new { width = size.Width, height = size.Height }).ToArray();

    public static bool IsFrameSize(int width, int height) => FrameSizes.Contains((width, height));

    public static int MaxFrameBytes => All.Max(quality => quality.Width * quality.Height * 3 / 2);
}

// The quality chosen in the OpenCam window, remembered between launches.
sealed class QualitySetting
{
    readonly string path;
    Quality current;

    public QualitySetting() : this(Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "OpenCam", "settings.json")) { }

    // Tests pass their own file so they don't change the user's saved setting.
    internal QualitySetting(string path)
    {
        this.path = path;
        try
        {
            using var file = File.OpenRead(path);
            current = Quality.Find(JsonDocument.Parse(file).RootElement.GetProperty("quality").GetString()) ?? Quality.Default;
        }
        catch (Exception error) when (error is IOException or JsonException or KeyNotFoundException or InvalidOperationException)
        {
            current = Quality.Default;
        }
    }

    public Quality Current => Volatile.Read(ref current);

    public void Set(Quality quality)
    {
        Volatile.Write(ref current, quality);
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            File.WriteAllText(path, JsonSerializer.Serialize(new { quality = quality.Id }));
        }
        catch (IOException) { /* The setting still applies for this session. */ }
    }
}
