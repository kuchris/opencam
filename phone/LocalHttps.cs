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
        var request = new CertificateRequest("CN=OpenCam", key, HashAlgorithmName.SHA256, RSASignaturePadding.Pkcs1);
        var names = new SubjectAlternativeNameBuilder();
        names.AddIpAddress(address);
        request.CertificateExtensions.Add(names.Build());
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

    static X509Certificate2 GetRoot(string rootPath)
    {
        using var store = new X509Store(StoreName.My, StoreLocation.CurrentUser);
        store.Open(OpenFlags.ReadWrite);
        if (File.Exists(rootPath))
        {
            using var rootFile = X509CertificateLoader.LoadCertificateFromFile(rootPath);
            foreach (var previous in store.Certificates.Find(X509FindType.FindByThumbprint, rootFile.Thumbprint, false))
            {
                if (previous.HasPrivateKey && previous.NotAfter > DateTime.Now.AddDays(30)) return previous;
                previous.Dispose();
            }
        }

        using var key = RSA.Create(3072);
        var request = new CertificateRequest("CN=OpenCam Local Camera", key, HashAlgorithmName.SHA256, RSASignaturePadding.Pkcs1);
        request.CertificateExtensions.Add(new X509BasicConstraintsExtension(true, true, 0, true));
        request.CertificateExtensions.Add(new X509KeyUsageExtension(X509KeyUsageFlags.KeyCertSign | X509KeyUsageFlags.CrlSign, true));
        request.CertificateExtensions.Add(new X509SubjectKeyIdentifierExtension(request.PublicKey, false));
        using var generated = request.CreateSelfSigned(DateTimeOffset.UtcNow.AddHours(-1), DateTimeOffset.UtcNow.AddYears(4));
        string password = Convert.ToHexString(RandomNumberGenerator.GetBytes(32));
        byte[] pfx = generated.Export(X509ContentType.Pfx, password);
        try
        {
            var root = X509CertificateLoader.LoadPkcs12(pfx, password, X509KeyStorageFlags.UserKeySet | X509KeyStorageFlags.PersistKeySet);
            store.Add(root);
            File.WriteAllBytes(rootPath, root.RawData);
            return root;
        }
        finally { CryptographicOperations.ZeroMemory(pfx); }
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
