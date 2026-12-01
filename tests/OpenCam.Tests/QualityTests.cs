using Xunit;

public class QualityTests
{
    [Fact]
    public void OffersThePresetsShownInTheWindow()
    {
        Assert.Equal(["720p30", "1080p30", "1080p60"], Quality.All.Select(quality => quality.Id));
        Assert.Equal("1080p30", Quality.Default.Id);
    }

    [Theory]
    [InlineData("720p30", 1280, 720, 30)]
    [InlineData("1080p30", 1920, 1080, 30)]
    [InlineData("1080p60", 1920, 1080, 60)]
    public void PresetsHaveTheExpectedFormat(string id, int width, int height, int framesPerSecond)
    {
        var quality = Quality.Find(id);
        Assert.NotNull(quality);
        Assert.Equal((width, height, framesPerSecond), (quality.Width, quality.Height, quality.FramesPerSecond));
        Assert.True(quality.Bitrate > 0);
    }

    [Theory]
    [InlineData(null)]
    [InlineData("")]
    [InlineData("4k60")]
    public void UnknownPresetsAreNotFound(string? id) => Assert.Null(Quality.Find(id));

    [Theory]
    [InlineData(1920, 1080, true)]
    [InlineData(1280, 720, true)]
    [InlineData(640, 360, false)]
    [InlineData(1080, 1920, false)]
    public void OnlyPresetSizesAreAcceptedAsFrames(int width, int height, bool accepted) =>
        Assert.Equal(accepted, Quality.IsFrameSize(width, height));

    [Fact]
    public void FrameSizesAreDistinctAndLargestFirst() =>
        Assert.Equal([(1920, 1080), (1280, 720)], Quality.FrameSizes);

    [Fact]
    public void LargestFrameIs1080pNv12() => Assert.Equal(1920 * 1080 * 3 / 2, Quality.MaxFrameBytes);
}

public sealed class QualitySettingTests : IDisposable
{
    readonly string directory = Directory.CreateTempSubdirectory("opencam-tests-").FullName;
    string SettingsFile => Path.Combine(directory, "settings.json");

    public void Dispose() => Directory.Delete(directory, recursive: true);

    [Fact]
    public void DefaultsWhenNothingIsSaved() =>
        Assert.Equal(Quality.Default, new QualitySetting(SettingsFile).Current);

    [Fact]
    public void RemembersTheChoiceBetweenLaunches()
    {
        new QualitySetting(SettingsFile).Set(Quality.Find("1080p60")!);
        Assert.Equal("1080p60", new QualitySetting(SettingsFile).Current.Id);
    }

    [Theory]
    [InlineData("not json")]
    [InlineData("{}")]
    [InlineData("""{"quality": 5}""")]
    [InlineData("""{"quality": "8k240"}""")]
    public void FallsBackToTheDefaultForABadFile(string contents)
    {
        File.WriteAllText(SettingsFile, contents);
        Assert.Equal(Quality.Default, new QualitySetting(SettingsFile).Current);
    }
}
