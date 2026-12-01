using System.Text.RegularExpressions;
using Xunit;

// The pipe protocol, camera formats and COM CLSID are written in C#, C++ and PowerShell.
// These tests fail when one copy changes without the others.
public partial class ProtocolConsistencyTests
{
    static readonly string Root = FindRepositoryRoot();
    static readonly string CameraHeader = File.ReadAllText(Path.Combine(Root, "camera", "Camera.h"));

    static string FindRepositoryRoot()
    {
        for (var directory = new DirectoryInfo(AppContext.BaseDirectory); directory != null; directory = directory.Parent)
        {
            if (File.Exists(Path.Combine(directory.FullName, "camera", "Camera.h"))) return directory.FullName;
        }
        throw new DirectoryNotFoundException("Couldn't find the repository root from " + AppContext.BaseDirectory);
    }

    [Fact]
    public void PipeNameMatchesTheCameraDll() =>
        Assert.Contains(@"\\pipe\\" + CameraPipe.DefaultPipeName + "\"", CameraHeader);

    [Fact]
    public void FrameMagicMatchesTheCameraDll()
    {
        var match = FrameMagicPattern().Match(CameraHeader);
        Assert.True(match.Success, "frameMagic not found in Camera.h");
        Assert.Equal(CameraPipe.FrameMagic, Convert.ToUInt32(match.Groups[1].Value, 16));
    }

    [Fact]
    public void EveryQualityPresetIsACameraFormat()
    {
        var formats = VideoFormatPattern().Matches(CameraHeader)
            .Select(match => (int.Parse(match.Groups[1].Value), int.Parse(match.Groups[2].Value), int.Parse(match.Groups[3].Value)))
            .ToHashSet();
        Assert.NotEmpty(formats);
        foreach (var quality in Quality.All)
            Assert.Contains((quality.Width, quality.Height, quality.FramesPerSecond), formats);
    }

    [Fact]
    public void LargestFrameFitsTheCameraDll()
    {
        int maxWidth = int.Parse(MaxSizePattern("maxWidth").Match(CameraHeader).Groups[1].Value);
        int maxHeight = int.Parse(MaxSizePattern("maxHeight").Match(CameraHeader).Groups[1].Value);
        Assert.All(Quality.All, quality => Assert.True(quality.Width <= maxWidth && quality.Height <= maxHeight));
    }

    [Fact]
    public void InstallerRegistersTheCameraClsid()
    {
        var clsid = ClsidPattern().Match(CameraHeader).Groups[1].Value;
        Assert.NotEmpty(clsid);
        Assert.Contains(clsid, File.ReadAllText(Path.Combine(Root, "Install-OpenCam.ps1")));
        Assert.Contains(clsid.Trim('{', '}'), CameraPipe.DefaultPipeName);
    }

    [Fact]
    public void FirewallRuleOpensThePhonePort()
    {
        var match = PhonePortPattern().Match(File.ReadAllText(Path.Combine(Root, "Install-OpenCam.ps1")));
        Assert.True(match.Success, "$phonePort not found in Install-OpenCam.ps1");
        Assert.Equal(Receiver.PhonePort, int.Parse(match.Groups[1].Value));
    }

    [GeneratedRegex(@"frameMagic\s*=\s*0x([0-9A-Fa-f]+)")]
    private static partial Regex FrameMagicPattern();

    [GeneratedRegex(@"\{(\d+),\s*(\d+),\s*(\d+)\}")]
    private static partial Regex VideoFormatPattern();

    [GeneratedRegex(@"\$phonePort\s*=\s*(\d+)")]
    private static partial Regex PhonePortPattern();

    [GeneratedRegex(@"cameraClsidText\[\]\s*=\s*L""(\{[0-9A-Fa-f-]+\})""")]
    private static partial Regex ClsidPattern();

    static Regex MaxSizePattern(string name) => new($@"{name}\s*=\s*(\d+)");
}
