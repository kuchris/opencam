using System.Diagnostics;

// OpenCam.CameraHost.exe registers the virtual camera while it runs. OpenCam starts it hidden,
// waits for its "OpenCam is running." line, and closes its standard input to stop it.
sealed class CameraHost : IDisposable
{
    readonly Process process;

    CameraHost(Process process) => this.process = process;

    public static async Task<CameraHost> StartAsync(CancellationToken cancellation)
    {
        string path = Path.Combine(AppContext.BaseDirectory, "OpenCam.CameraHost.exe");
        if (!File.Exists(path)) throw new FileNotFoundException("The OpenCam camera component is missing. Reinstall OpenCam.", path);
        var process = Process.Start(new ProcessStartInfo(path)
        {
            RedirectStandardInput = true,
            RedirectStandardOutput = true,
            CreateNoWindow = true,
        }) ?? throw new InvalidOperationException("Windows couldn't start the OpenCam camera component.");
        var host = new CameraHost(process);
        try
        {
            var banner = await process.StandardOutput.ReadLineAsync(cancellation);
            if (banner == null || !banner.StartsWith("OpenCam is running.", StringComparison.Ordinal))
                throw new InvalidOperationException("Couldn't start the virtual camera. Reinstall OpenCam, then check the Windows camera privacy settings.");
            return host;
        }
        catch
        {
            host.Dispose();
            throw;
        }
    }

    // Completes if the camera host stops on its own, for example when the camera service fails.
    public Task Exited => process.WaitForExitAsync();

    public int ExitCode => process.ExitCode;

    public void Dispose()
    {
        if (!process.HasExited)
        {
            process.StandardInput.Close();
            if (!process.WaitForExit(4000)) process.Kill();
        }
        process.Dispose();
    }
}
