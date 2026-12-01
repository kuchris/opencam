using System.Net;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
using Xunit;

// The iPhone trusts OpenCam's local CA, so it must only ever vouch for private IPv4 addresses.
// These tests build an in-memory CA with OpenCam's constraint and let Windows validate leaf certificates.
public sealed class LocalCertificateTests : IDisposable
{
    readonly RSA rootKey = RSA.Create(2048);
    readonly X509Certificate2 root;

    public LocalCertificateTests()
    {
        var request = new CertificateRequest("CN=OpenCam Test Root", rootKey, HashAlgorithmName.SHA256, RSASignaturePadding.Pkcs1);
        request.CertificateExtensions.Add(new X509BasicConstraintsExtension(true, true, 0, true));
        request.CertificateExtensions.Add(new X509KeyUsageExtension(X509KeyUsageFlags.KeyCertSign, true));
        request.CertificateExtensions.Add(LocalHttps.LocalNetworkOnly());
        request.CertificateExtensions.Add(new X509SubjectKeyIdentifierExtension(request.PublicKey, false));
        root = request.CreateSelfSigned(DateTimeOffset.UtcNow.AddHours(-1), DateTimeOffset.UtcNow.AddDays(1));
    }

    public void Dispose()
    {
        root.Dispose();
        rootKey.Dispose();
    }

    [Fact]
    public void ConstraintIsCriticalNameConstraints()
    {
        var extension = LocalHttps.LocalNetworkOnly();
        Assert.Equal("2.5.29.30", extension.Oid?.Value);
        Assert.True(extension.Critical);
    }

    [Theory]
    [InlineData("10.0.0.5")]
    [InlineData("172.16.0.1")]
    [InlineData("172.31.255.254")]
    [InlineData("192.168.1.20")]
    [InlineData("100.64.1.35")]
    [InlineData("100.127.255.1")]
    public void TrustedForPrivateAddresses(string address) =>
        Assert.True(Validates(names => names.AddIpAddress(IPAddress.Parse(address))));

    [Theory]
    [InlineData("8.8.8.8")]
    [InlineData("172.32.0.1")]
    [InlineData("100.128.0.1")]
    [InlineData("2001:db8::1")]
    [InlineData("fe80::1")]
    public void RejectedForOtherAddresses(string address) =>
        Assert.False(Validates(names => names.AddIpAddress(IPAddress.Parse(address))));

    [Theory]
    [InlineData("www.apple.com")]
    [InlineData("mybank.com")]
    [InlineData("localhost")]
    public void RejectedForWebsites(string host) => Assert.False(Validates(names => names.AddDnsName(host)));

    [Fact]
    public void RejectedWhenAWebsiteIsAddedToAPrivateAddress() =>
        Assert.False(Validates(names =>
        {
            names.AddIpAddress(IPAddress.Parse("192.168.1.2"));
            names.AddDnsName("google.com");
        }));

    bool Validates(Action<SubjectAlternativeNameBuilder> addNames)
    {
        using var key = RSA.Create(2048);
        var request = new CertificateRequest(new X500DistinguishedName(""), key, HashAlgorithmName.SHA256, RSASignaturePadding.Pkcs1);
        var names = new SubjectAlternativeNameBuilder();
        addNames(names);
        request.CertificateExtensions.Add(names.Build(critical: true));
        request.CertificateExtensions.Add(new X509EnhancedKeyUsageExtension(new OidCollection { new("1.3.6.1.5.5.7.3.1") }, false));
        using var leaf = request.Create(root, DateTimeOffset.UtcNow.AddMinutes(-5), DateTimeOffset.UtcNow.AddHours(1), RandomNumberGenerator.GetBytes(16));
        using var chain = new X509Chain();
        chain.ChainPolicy.TrustMode = X509ChainTrustMode.CustomRootTrust;
        chain.ChainPolicy.CustomTrustStore.Add(root);
        chain.ChainPolicy.RevocationMode = X509RevocationMode.NoCheck;
        return chain.Build(leaf);
    }
}
