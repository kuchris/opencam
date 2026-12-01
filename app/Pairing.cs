using System.Security.Cryptography;

sealed record Description(Guid Id, string Sdp);

sealed class Pairing
{
    readonly object gate = new();
    Description? offer;
    Description? answer;

    public string PhoneToken { get; } = NewToken();
    public string DesktopToken { get; } = NewToken();

    public Description? GetOffer() { lock (gate) return offer; }

    public Description? GetAnswer(Guid id) { lock (gate) return answer?.Id == id ? answer : null; }

    public void Reset(Description next, CameraPipe camera)
    {
        lock (gate)
        {
            offer = next;
            answer = null;
            camera.Clear();
        }
    }

    public bool SetAnswer(Description next)
    {
        lock (gate)
        {
            if (offer?.Id != next.Id || !Valid(next)) return false;
            answer = next;
            return true;
        }
    }

    public bool Publish(Guid id, byte[] pixels, int width, int height, CameraPipe camera)
    {
        lock (gate)
        {
            if (answer?.Id != id) return false;
            camera.Publish(pixels, width, height);
            return true;
        }
    }

    public void Stop(Guid id, CameraPipe camera)
    {
        lock (gate)
        {
            if (offer?.Id != id) return;
            offer = null;
            answer = null;
            camera.Clear();
        }
    }

    public static bool Valid(Description description) => description.Id != Guid.Empty && description.Sdp is { Length: > 0 and <= 32768 };
    static string NewToken() => Convert.ToHexString(RandomNumberGenerator.GetBytes(16)).ToLowerInvariant();
}
