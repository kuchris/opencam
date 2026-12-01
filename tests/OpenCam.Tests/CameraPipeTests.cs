using System.Buffers.Binary;
using System.IO.Pipes;
using Xunit;

// Reads the pipe the way OpenCamSource.dll does, on a private pipe name.
public sealed class CameraPipeTests : IAsyncLifetime
{
    readonly string name = "OpenCam.Tests." + Guid.NewGuid();
    readonly CancellationTokenSource stopping = new();
    CameraPipe pipe = null!;
    NamedPipeClientStream client = null!;

    public async Task InitializeAsync()
    {
        pipe = new CameraPipe(name);
        await pipe.StartAsync(stopping.Token);
        client = new NamedPipeClientStream(".", name, PipeDirection.In);
        await client.ConnectAsync(5000);
    }

    public async Task DisposeAsync()
    {
        await client.DisposeAsync();
        stopping.Cancel();
        await pipe.StopAsync(CancellationToken.None);
        pipe.Dispose();
    }

    async Task<(uint Magic, int Width, int Height, byte[] Pixels)> ReadFrame()
    {
        using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(5));
        var header = new byte[8];
        await client.ReadExactlyAsync(header, timeout.Token);
        int width = BinaryPrimitives.ReadUInt16LittleEndian(header.AsSpan(4));
        int height = BinaryPrimitives.ReadUInt16LittleEndian(header.AsSpan(6));
        var pixels = new byte[width * height * 3 / 2];
        await client.ReadExactlyAsync(pixels, timeout.Token);
        return (BinaryPrimitives.ReadUInt32LittleEndian(header), width, height, pixels);
    }

    static byte[] Frame(int width, int height, byte value)
    {
        var pixels = new byte[width * height * 3 / 2];
        Array.Fill(pixels, value);
        return pixels;
    }

    [Theory]
    [InlineData(1920, 1080)]
    [InlineData(1280, 720)]
    public async Task SendsHeaderThenPixels(int width, int height)
    {
        var read = ReadFrame();
        pipe.Publish(Frame(width, height, 42), width, height);
        var frame = await read;
        Assert.Equal(CameraPipe.FrameMagic, frame.Magic);
        Assert.Equal((width, height), (frame.Width, frame.Height));
        Assert.All(frame.Pixels, value => Assert.Equal(42, value));
    }

    [Fact]
    public async Task SendsEachNewFrameAsItArrives()
    {
        foreach (byte value in new byte[] { 1, 2, 3 })
        {
            var read = ReadFrame();
            pipe.Publish(Frame(1280, 720, value), 1280, 720);
            Assert.Equal(value, (await read).Pixels[0]);
        }
    }

    [Fact]
    public async Task SendsNothingAfterClear()
    {
        pipe.Publish(Frame(1280, 720, 7), 1280, 720);
        Assert.Equal(7, (await ReadFrame()).Pixels[0]);
        pipe.Clear();
        var next = ReadFrame();
        Assert.NotSame(next, await Task.WhenAny(next, Task.Delay(700)));
    }
}
