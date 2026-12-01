using System.Formats.Asn1;
using System.Net;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
using System.Xml.Linq;

sealed class LocalHttps : IDisposable
{
    public X509Certificate2 ServerCertificate { get; }
    public string ProfilePath { get; }

    public LocalHttps(IPAddress address)
    {
        string directory = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "OpenCam");
        Directory.CreateDirectory(directory);
        string rootPath = Path.Combine(directory, "OpenCam-Root.cer");
        using var root = GetRoot(rootPath);

        using var key = RSA.Create(2048);
        // Empty subject so no common name can be read as a DNS name against the root's name constraints.
        var request = new CertificateRequest(new X500DistinguishedName(""), key, HashAlgorithmName.SHA256, RSASignaturePadding.Pkcs1);
        var names = new SubjectAlternativeNameBuilder();
        names.AddIpAddress(address);
        request.CertificateExtensions.Add(names.Build(critical: true));
        request.CertificateExtensions.Add(new X509BasicConstraintsExtension(false, false, 0, true));
        request.CertificateExtensions.Add(new X509KeyUsageExtension(X509KeyUsageFlags.DigitalSignature, true));
        request.CertificateExtensions.Add(new X509EnhancedKeyUsageExtension(new OidCollection { new("1.3.6.1.5.5.7.3.1") }, false));
        request.CertificateExtensions.Add(X509AuthorityKeyIdentifierExtension.CreateFromCertificate(root, true, false));
        using var server = request.Create(root, DateTimeOffset.UtcNow.AddMinutes(-5), DateTimeOffset.UtcNow.AddDays(14), RandomNumberGenerator.GetBytes(16));
        using var signed = server.CopyWithPrivateKey(key);
        string serverPassword = Convert.ToHexString(RandomNumberGenerator.GetBytes(32));
        byte[] serverPfx = signed.Export(X509ContentType.Pfx, serverPassword);
        try
        {
            // Windows Schannel needs a certificate key accessible through the Windows key store.
            ServerCertificate = X509CertificateLoader.LoadPkcs12(serverPfx, serverPassword, X509KeyStorageFlags.UserKeySet);
        }
        finally { CryptographicOperations.ZeroMemory(serverPfx); }

        ProfilePath = Path.Combine(directory, "OpenCam-Trust.mobileconfig");
        string suffix = root.Thumbprint.ToLowerInvariant();
        var certificatePayload = Dictionary(
            ("PayloadType", "com.apple.security.root"),
            ("PayloadIdentifier", "local.opencam.root." + suffix),
            ("PayloadUUID", ProfileId(root, 0)),
            ("PayloadVersion", new XElement("integer", 1)),
            ("PayloadDisplayName", "OpenCam Local Camera"),
            ("PayloadContent", new XElement("data", Convert.ToBase64String(root.RawData))));
        var profile = Dictionary(
            ("PayloadType", "Configuration"),
            ("PayloadIdentifier", "local.opencam.trust." + suffix),
            ("PayloadUUID", ProfileId(root, 1)),
            ("PayloadVersion", new XElement("integer", 1)),
            ("PayloadDisplayName", "OpenCam Local Camera"),
            ("PayloadDescription", "Trust this Windows computer's OpenCam camera page."),
            ("PayloadContent", new XElement("array", certificatePayload)));
        new XDocument(new XDeclaration("1.0", "UTF-8", null),
            new XDocumentType("plist", "-//Apple//DTD PLIST 1.0//EN", "http://www.apple.com/DTDs/PropertyList-1.0.dtd", null),
            new XElement("plist", new XAttribute("version", "1.0"), profile)).Save(ProfilePath);
    }

    public void Dispose() => ServerCertificate.Dispose();

    const string RootSubject = "CN=OpenCam Local Camera";
    const string NameConstraintsOid = "2.5.29.30";

    static X509Certificate2 GetRoot(string rootPath)
    {
        using var store = new X509Store(StoreName.My, StoreLocation.CurrentUser);
        store.Open(OpenFlags.ReadWrite);
        if (File.Exists(rootPath))
        {
            using var rootFile = X509CertificateLoader.LoadCertificateFromFile(rootPath);
            foreach (var previous in store.Certificates.Find(X509FindType.FindByThumbprint, rootFile.Thumbprint, false))
            {
                // Roots made before name constraints existed could vouch for any website, so they are replaced.
                if (previous.HasPrivateKey && previous.NotAfter > DateTime.Now.AddDays(30) &&
                    previous.Extensions[NameConstraintsOid] != null) return previous;
                previous.Dispose();
            }
        }

        using var key = RSA.Create(3072);
        var request = new CertificateRequest(RootSubject, key, HashAlgorithmName.SHA256, RSASignaturePadding.Pkcs1);
        request.CertificateExtensions.Add(new X509BasicConstraintsExtension(true, true, 0, true));
        request.CertificateExtensions.Add(new X509KeyUsageExtension(X509KeyUsageFlags.KeyCertSign | X509KeyUsageFlags.CrlSign, true));
        request.CertificateExtensions.Add(new X509EnhancedKeyUsageExtension(new OidCollection { new("1.3.6.1.5.5.7.3.1") }, false));
        request.CertificateExtensions.Add(LocalNetworkOnly());
        request.CertificateExtensions.Add(new X509SubjectKeyIdentifierExtension(request.PublicKey, false));
        using var generated = request.CreateSelfSigned(DateTimeOffset.UtcNow.AddHours(-1), DateTimeOffset.UtcNow.AddYears(4));
        string password = Convert.ToHexString(RandomNumberGenerator.GetBytes(32));
        byte[] pfx = generated.Export(X509ContentType.Pfx, password);
        try
        {
            var root = X509CertificateLoader.LoadPkcs12(pfx, password, X509KeyStorageFlags.UserKeySet | X509KeyStorageFlags.PersistKeySet);
            store.Add(root);
            RemoveOldRoots(store, root.Thumbprint);
            File.WriteAllBytes(rootPath, root.RawData);
            return root;
        }
        finally { CryptographicOperations.ZeroMemory(pfx); }
    }

    // Limits the root to HTTPS for private IPv4 addresses: no DNS names (only the reserved
    // "invalid" domain is permitted), no public IPv4 addresses and no IPv6 addresses.
    internal static X509Extension LocalNetworkOnly()
    {
        var ipAddress = new Asn1Tag(TagClass.ContextSpecific, 7);
        var writer = new AsnWriter(AsnEncodingRules.DER);
        using (writer.PushSequence())
        {
            using (writer.PushSequence(new Asn1Tag(TagClass.ContextSpecific, 0, isConstructed: true)))
            {
                foreach (byte[] range in new[]
                {
                    new byte[] { 10, 0, 0, 0, 255, 0, 0, 0 },
                    new byte[] { 172, 16, 0, 0, 255, 240, 0, 0 },
                    new byte[] { 192, 168, 0, 0, 255, 255, 0, 0 },
                    new byte[] { 100, 64, 0, 0, 255, 192, 0, 0 },
                })
                {
                    using (writer.PushSequence()) writer.WriteOctetString(range, ipAddress);
                }
                using (writer.PushSequence())
                    writer.WriteCharacterString(UniversalTagNumber.IA5String, "invalid", new Asn1Tag(TagClass.ContextSpecific, 2));
            }
            using (writer.PushSequence(new Asn1Tag(TagClass.ContextSpecific, 1, isConstructed: true)))
            {
                using (writer.PushSequence()) writer.WriteOctetString(new byte[32], ipAddress);
            }
        }
        return new X509Extension(NameConstraintsOid, writer.Encode(), critical: true);
    }

    static void RemoveOldRoots(X509Store store, string keep)
    {
        foreach (var old in store.Certificates.Find(X509FindType.FindBySubjectDistinguishedName, RootSubject, false))
        {
            using (old)
            {
                if (old.Thumbprint == keep || old.Issuer != old.Subject) continue;
                store.Remove(old);
                try
                {
                    using var oldKey = old.GetRSAPrivateKey();
                    if (oldKey is RSACng cng) cng.Key.Delete();
                    else if (oldKey is RSACryptoServiceProvider csp) { csp.PersistKeyInCsp = false; csp.Clear(); }
                }
                catch (CryptographicException) { }
            }
        }
    }

    static string ProfileId(X509Certificate2 root, byte role)
    {
        var bytes = root.GetCertHash(HashAlgorithmName.SHA256);
        bytes[0] ^= role;
        return new Guid(bytes.AsSpan(0, 16)).ToString().ToUpperInvariant();
    }

    static XElement Dictionary(params (string Key, object Value)[] entries) => new("dict",
        entries.Select(entry => new object[] { new XElement("key", entry.Key), entry.Value is XElement node ? node : new XElement("string", entry.Value) }));
}
