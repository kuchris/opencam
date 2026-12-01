using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.WinForms;

static class Program
{
    [STAThread]
    public static int Main(string[] args)
    {
        if (args.Contains("--no-browser"))
            return Receiver.RunAsync(args, session =>
            {
                Console.WriteLine($"Windows: {session.Desktop}");
                Console.WriteLine($"iPhone:   {session.Phone}");
                Console.WriteLine("OpenCam is running.");
            }).GetAwaiter().GetResult();

        ApplicationConfiguration.Initialize();
        using var window = new OpenCamWindow(args);
        Application.Run(window);
        return window.ExitCode;
    }
}

sealed class OpenCamWindow : Form
{
    readonly string[] args;
    readonly CancellationTokenSource stopping = new();
    readonly WebView2 view = new() { Dock = DockStyle.Fill, DefaultBackgroundColor = Color.FromArgb(20, 27, 26) };
    readonly Label startup = new()
    {
        Dock = DockStyle.Fill,
        Text = "正在開啟 OpenCam…",
        TextAlign = ContentAlignment.MiddleCenter,
        ForeColor = Color.White,
        BackColor = Color.FromArgb(20, 27, 26),
    };
    Task<int>? receiver;
    bool closing;

    public int ExitCode { get; private set; }

    public OpenCamWindow(string[] args)
    {
        this.args = args;
        Text = "OpenCam";
        ClientSize = new Size(940, 660);
        MinimumSize = new Size(500, 480);
        StartPosition = FormStartPosition.CenterScreen;
        Controls.Add(view);
        Controls.Add(startup);
        startup.BringToFront();
    }

    protected override async void OnShown(EventArgs e)
    {
        base.OnShown(e);
        var session = new TaskCompletionSource<ReceiverSession>(TaskCreationOptions.RunContinuationsAsynchronously);
        try
        {
            string dataFolder = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "OpenCam", "WebView2");
            var environment = await CoreWebView2Environment.CreateAsync(userDataFolder: dataFolder);
            if (IsDisposed || closing) return;
            await view.EnsureCoreWebView2Async(environment);
            if (IsDisposed || closing) return;
            receiver = Task.Run(() => Receiver.RunAsync(args, result => session.TrySetResult(result), stopping.Token));
            if (await Task.WhenAny(session.Task, receiver) == session.Task && !IsDisposed && !closing)
            {
                var desktop = (await session.Task).Desktop;
                view.CoreWebView2.NavigationStarting += (_, navigation) =>
                {
                    if (!Uri.TryCreate(navigation.Uri, UriKind.Absolute, out Uri? target) ||
                        target.Scheme != desktop.Scheme || target.Host != desktop.Host || target.Port != desktop.Port)
                        navigation.Cancel = true;
                };
                view.CoreWebView2.NewWindowRequested += (_, navigation) => navigation.Handled = true;
                view.CoreWebView2.Settings.AreDefaultContextMenusEnabled = false;
                view.CoreWebView2.NavigationCompleted += (_, navigation) =>
                {
                    if (navigation.IsSuccess) startup.Visible = false;
                    else if (!closing) startup.Text = "未能載入配對頁。請關閉後再開 OpenCam。";
                };
                view.Source = desktop;
            }
            ExitCode = await receiver;
            if (ExitCode != 0 && !closing)
                MessageBox.Show(this, "虛擬攝影機已停止。請重新開啟 OpenCam。", Text, MessageBoxButtons.OK, MessageBoxIcon.Error);
        }
        catch (OperationCanceledException) when (closing) { }
        catch (Exception error)
        {
            ExitCode = 1;
            if (!closing)
                MessageBox.Show(this, error is WebView2RuntimeNotFoundException
                    ? "請安裝 Microsoft Edge WebView2 Runtime，再開啟 OpenCam。"
                    : error.Message, Text, MessageBoxButtons.OK, MessageBoxIcon.Error);
        }
        if (!IsDisposed && !closing) Close();
    }

    protected override async void OnFormClosing(FormClosingEventArgs e)
    {
        base.OnFormClosing(e);
        if (receiver is { IsCompleted: false })
        {
            e.Cancel = true;
            if (closing) return;
            closing = true;
            Enabled = false;
            stopping.Cancel();
            try { await receiver; }
            catch (OperationCanceledException) { }
            catch (Exception) { ExitCode = 1; }
            Close();
            return;
        }
        closing = true;
        stopping.Cancel();
    }

    protected override void Dispose(bool disposing)
    {
        if (disposing) stopping.Dispose();
        base.Dispose(disposing);
    }
}
