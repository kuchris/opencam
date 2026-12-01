using System.Buffers.Binary;
using System.IO.Pipes;
using System.Security.AccessControl;
using System.Security.Principal;

// Sends the newest phone frame to the camera media source (OpenCamSource.dll) through a local pipe.
// Each frame is an 8-byte header ("NV12" magic, width, height) followed by NV12 pixels.
sealed class CameraPipe : BackgroundService
{
    // Must match pipeName and frameMagic in camera/Camera.h.
    internal const string DefaultPipeName = "OpenCam.Video.A0DD165D-43A5-4A9B-934A-0E411FFB5555";
    internal const uint FrameMagic = 0x3231564E;
    readonly string pipeName;
    sealed record Frame(byte[] Header, byte[] Pixels, long Expires);
    Frame? frame;
    TaskCompletionSource arrived = NewSignal();

    public CameraPipe() : this(DefaultPipeName) { }

    // Tests use their own pipe name so they don't collide with a running OpenCam.
    internal CameraPipe(string pipeName) => this.pipeName = pipeName;

    static TaskCompletionSource NewSignal() => new(TaskCreationOptions.RunContinuationsAsynchronously);

    public void Publish(byte[] pixels, int width, int height)
    {
        var header = new byte[8];
        BinaryPrimitives.WriteUInt32LittleEndian(header, FrameMagic);
        BinaryPrimitives.WriteUInt16LittleEndian(header.AsSpan(4), (ushort)width);
        BinaryPrimitives.WriteUInt16LittleEndian(header.AsSpan(6), (ushort)height);
        Volatile.Write(ref frame, new Frame(header, pixels, Environment.TickCount64 + 1000));
        Interlocked.Exchange(ref arrived, NewSignal()).TrySetResult();
    }

    public void Clear() => Volatile.Write(ref frame, null);

    protected override async Task ExecuteAsync(CancellationToken cancellation)
    {
        var pipes = new List<Task>();
        var security = new PipeSecurity();
        using var identity = WindowsIdentity.GetCurrent();
        security.AddAccessRule(new PipeAccessRule(identity.User!, PipeAccessRights.FullControl, AccessControlType.Allow));
        foreach (var account in new[] { WellKnownSidType.LocalServiceSid, WellKnownSidType.LocalSystemSid })
        {
            security.AddAccessRule(new PipeAccessRule(new SecurityIdentifier(account, null), PipeAccessRights.Read, AccessControlType.Allow));
        }
        security.AddAccessRule(new PipeAccessRule(new SecurityIdentifier(WellKnownSidType.NetworkSid, null), PipeAccessRights.FullControl, AccessControlType.Deny));

        try
        {
            while (!cancellation.IsCancellationRequested)
            {
                var pipe = NamedPipeServerStreamAcl.Create(pipeName, PipeDirection.Out, NamedPipeServerStream.MaxAllowedServerInstances,
                    PipeTransmissionMode.Byte, PipeOptions.Asynchronous, 0, Quality.MaxFrameBytes * 2, security);
                try { await pipe.WaitForConnectionAsync(cancellation); }
                catch { await pipe.DisposeAsync(); throw; }
                pipes.RemoveAll(task => task.IsCompleted);
                pipes.Add(StreamFrames(pipe, cancellation));
            }
        }
        catch (OperationCanceledException) when (cancellation.IsCancellationRequested) { }
        finally { await Task.WhenAll(pipes); }
    }

    private async Task StreamFrames(NamedPipeServerStream pipe, CancellationToken cancellation)
    {
        await using var connection = pipe;
        Frame? previous = null;
        try
        {
            while (!cancellation.IsCancellationRequested)
            {
                // Take the signal before reading the frame so a frame published in between still wakes us.
                Task next = Volatile.Read(ref arrived).Task;
                Frame? latest = Volatile.Read(ref frame);
                if (latest != null && latest.Expires >= Environment.TickCount64 && !ReferenceEquals(previous, latest))
                {
                    await pipe.WriteAsync(latest.Header, cancellation);
                    await pipe.WriteAsync(latest.Pixels, cancellation);
                    previous = latest;
                    continue;
                }
                await Task.WhenAny(next, Task.Delay(500, cancellation));
            }
        }
        catch (IOException) { /* The camera consumer closed its preview. */ }
        catch (OperationCanceledException) when (cancellation.IsCancellationRequested) { }
    }
}
