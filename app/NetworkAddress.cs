using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;

// Picks the Windows LAN address the iPhone connects to.
static class NetworkAddress
{
    // Uses "--ip <address>" when given, otherwise the first Ethernet or Wi-Fi IPv4 address with a gateway.
    public static IPAddress Choose(string[] args)
    {
        int ipOption = Array.IndexOf(args, "--ip");
        IPAddress address = ipOption >= 0 && ipOption + 1 < args.Length
            ? IPAddress.Parse(args[ipOption + 1])
            : FindLanAddress();
        if (address.AddressFamily != AddressFamily.InterNetwork || IPAddress.IsLoopback(address))
            throw new InvalidOperationException("Choose the Windows PC's LAN IPv4 address with --ip.");
        return address;
    }

    static IPAddress FindLanAddress()
    {
        var networks = NetworkInterface.GetAllNetworkInterfaces()
            .Where(n => n.OperationalStatus == OperationalStatus.Up &&
                n.NetworkInterfaceType is NetworkInterfaceType.Ethernet or NetworkInterfaceType.Wireless80211);
        foreach (var network in networks)
        {
            var properties = network.GetIPProperties();
            if (!properties.GatewayAddresses.Any(g => g.Address.AddressFamily == AddressFamily.InterNetwork)) continue;
            var candidate = properties.UnicastAddresses.FirstOrDefault(a => a.Address.AddressFamily == AddressFamily.InterNetwork);
            if (candidate != null) return candidate.Address;
        }
        throw new InvalidOperationException("Connect Windows to the local network or specify its IPv4 address with --ip.");
    }
}
