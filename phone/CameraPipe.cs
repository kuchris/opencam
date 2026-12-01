using System.IO.Pipes;
using System.Security.AccessControl;
using System.Security.Principal;

sealed class CameraPipe : BackgroundService
{
    public const int FrameSize = 640 * 360 * 3 / 2;
    const string PipeName = "OpenCam.Video.A0DD165D-43A5-4A9B-934A-0E411FFB5555";
    sealed record Frame(byte[] Pixels, long Expires);
    Frame? frame;

    public void Publish(byte[]? pixels) => Volatile.Write(ref frame,
        pixels == null ? null : new Frame(pixels, Environment.TickCount64 + 1000));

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
                var pipe = NamedPipeServerStreamAcl.Create(PipeName, PipeDirection.Out, NamedPipeServerStream.MaxAllowedServerInstances,
                    PipeTransmissionMode.Byte, PipeOptions.Asynchronous, 0, FrameSize * 2, security);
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
        using var timer = new PeriodicTimer(TimeSpan.FromMilliseconds(25));
        Frame? previous = null;
        try
        {
            while (await timer.WaitForNextTickAsync(cancellation))
            {
                Frame? latest = Volatile.Read(ref frame);
                if (latest == null || latest.Expires < Environment.TickCount64 || ReferenceEquals(previous, latest)) continue;
                await pipe.WriteAsync(latest.Pixels, cancellation);
                previous = latest;
            }
        }
        catch (IOException) { /* The camera consumer closed its preview. */ }
        catch (OperationCanceledException) when (cancellation.IsCancellationRequested) { }
    }
}
