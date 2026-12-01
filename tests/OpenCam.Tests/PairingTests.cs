using Xunit;

public class PairingTests
{
    readonly Pairing pairing = new();
    readonly CameraPipe camera = new("OpenCam.Tests.Unused." + Guid.NewGuid());
    static Description Offer() => new(Guid.NewGuid(), "v=0 offer");

    [Fact]
    public void TokensAreRandomAndSeparateForDesktopAndPhone()
    {
        Assert.Matches("^[0-9a-f]{32}$", pairing.DesktopToken);
        Assert.Matches("^[0-9a-f]{32}$", pairing.PhoneToken);
        Assert.NotEqual(pairing.DesktopToken, pairing.PhoneToken);
        Assert.NotEqual(pairing.PhoneToken, new Pairing().PhoneToken);
    }

    [Fact]
    public void RejectsEmptyOrOversizedDescriptions()
    {
        Assert.False(Pairing.Valid(new Description(Guid.Empty, "v=0")));
        Assert.False(Pairing.Valid(new Description(Guid.NewGuid(), "")));
        Assert.False(Pairing.Valid(new Description(Guid.NewGuid(), new string('a', 32769))));
        Assert.True(Pairing.Valid(new Description(Guid.NewGuid(), new string('a', 32768))));
    }

    [Fact]
    public void AnswerOnlyMatchesTheCurrentOffer()
    {
        var offer = Offer();
        pairing.Reset(offer, camera);
        Assert.Equal(offer, pairing.GetOffer());

        Assert.False(pairing.SetAnswer(new Description(Guid.NewGuid(), "v=0 answer")));
        Assert.True(pairing.SetAnswer(new Description(offer.Id, "v=0 answer")));
        Assert.Equal("v=0 answer", pairing.GetAnswer(offer.Id)?.Sdp);
        Assert.Null(pairing.GetAnswer(Guid.NewGuid()));
    }

    [Fact]
    public void NewOfferReplacesTheSessionAndClearsTheAnswer()
    {
        var first = Offer();
        pairing.Reset(first, camera);
        pairing.SetAnswer(new Description(first.Id, "v=0 answer"));

        var second = Offer();
        pairing.Reset(second, camera);
        Assert.Equal(second, pairing.GetOffer());
        Assert.Null(pairing.GetAnswer(first.Id));
        Assert.False(pairing.Publish(first.Id, new byte[1280 * 720 * 3 / 2], 1280, 720, camera));
    }

    [Fact]
    public void FramesAreOnlyAcceptedForTheAnsweredSession()
    {
        var offer = Offer();
        pairing.Reset(offer, camera);
        var pixels = new byte[1280 * 720 * 3 / 2];
        Assert.False(pairing.Publish(offer.Id, pixels, 1280, 720, camera));

        pairing.SetAnswer(new Description(offer.Id, "v=0 answer"));
        Assert.True(pairing.Publish(offer.Id, pixels, 1280, 720, camera));
        Assert.False(pairing.Publish(Guid.NewGuid(), pixels, 1280, 720, camera));
    }

    [Fact]
    public void StopOnlyEndsTheMatchingSession()
    {
        var offer = Offer();
        pairing.Reset(offer, camera);
        pairing.Stop(Guid.NewGuid(), camera);
        Assert.Equal(offer, pairing.GetOffer());

        pairing.Stop(offer.Id, camera);
        Assert.Null(pairing.GetOffer());
    }
}
