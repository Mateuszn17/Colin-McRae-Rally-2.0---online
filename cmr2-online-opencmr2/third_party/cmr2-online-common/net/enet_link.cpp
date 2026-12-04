#include "enet_link.h"

#include <enet/enet.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

#ifdef _WIN32
#include <ws2tcpip.h>
#else
#include <ifaddrs.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

namespace cmr2 {

bool EnsureEnet()
{
    static std::once_flag once;
    static bool ok = false;
    std::call_once(once, [] { ok = enet_initialize() == 0; });
    return ok;
}

bool ParseServerAddress(const std::string &text, std::string &host, uint16_t &port)
{
    std::string s;
    for (char c : text)
        if (!std::isspace((unsigned char)c))
            s += c;
    if (s.empty())
        return false;
    port = kDefaultServerPort;
    size_t colon = s.rfind(':');
    if (colon != std::string::npos && s.find(':') == colon) { // one colon: host:port (no IPv6 yet)
        std::string p = s.substr(colon + 1);
        if (p.empty() || p.size() > 5 || p.find_first_not_of("0123456789") != std::string::npos)
            return false;
        long value = std::strtol(p.c_str(), nullptr, 10);
        if (value < 1 || value > 65535)
            return false;
        port = uint16_t(value);
        s = s.substr(0, colon);
    } else if (colon != std::string::npos) {
        return false;
    }
    if (s.empty() || s.size() > 253)
        return false;
    host = s;
    return true;
}

static std::vector<uint32_t> PrivateIPv4Addresses()
{
    std::vector<uint32_t> found;
    auto add = [&](uint32_t a) {
        uint8_t o[4];
        memcpy(o, &a, 4);
        bool lan = o[0] == 10 || (o[0] == 172 && (o[1] & 0xF0) == 16) || (o[0] == 192 && o[1] == 168) ||
                   (o[0] == 100 && (o[1] & 0xC0) == 64);
        if (lan && found.size() < proto::kMaxDirectAddresses &&
            std::find(found.begin(), found.end(), a) == found.end())
            found.push_back(a);
    };
#ifdef _WIN32
    EnsureEnet(); // WSAStartup
    char name[256] = {};
    if (gethostname(name, sizeof(name)) == 0) {
        addrinfo hints = {};
        hints.ai_family = AF_INET;
        addrinfo *list = nullptr;
        if (getaddrinfo(name, nullptr, &hints, &list) == 0) {
            for (addrinfo *a = list; a; a = a->ai_next)
                add(reinterpret_cast<sockaddr_in *>(a->ai_addr)->sin_addr.s_addr);
            freeaddrinfo(list);
        }
    }
#else
    ifaddrs *list = nullptr;
    if (getifaddrs(&list) == 0) {
        for (ifaddrs *a = list; a; a = a->ifa_next)
            if (a->ifa_addr && a->ifa_addr->sa_family == AF_INET)
                add(reinterpret_cast<sockaddr_in *>(a->ifa_addr)->sin_addr.s_addr);
        freeifaddrs(list);
    }
#endif
    return found;
}

namespace {

class EnetLink;
thread_local EnetLink *t_link = nullptr; // the link whose thread is servicing ENet

class EnetLink final : public Link {
public:
    explicit EnetLink(std::string address) : m_address(std::move(address)) {}
    ~EnetLink() override { Close(); }

    bool Connect(std::string &error) override
    {
        if (m_thread.joinable())
            return true;
        std::string host;
        uint16_t port;
        if (!ParseServerAddress(m_address, host, port)) {
            error = "not a server address: \"" + m_address + "\"";
            return false;
        }
        if (!EnsureEnet()) {
            error = "network initialization failed";
            return false;
        }
        ENetAddress address = {};
        address.port = port;
        if (enet_address_set_host(&address, host.c_str()) != 0) { // DNS lookup (blocking)
            error = "cannot find the address \"" + host + "\"";
            return false;
        }
        m_host = enet_host_create(nullptr, 1, proto::kChannelCount, 0, 0);
        if (!m_host) {
            error = "cannot create a UDP socket";
            return false;
        }
        // ENet allows 32 MB packets by default; the server's biggest (room list) is far smaller.
        m_host->maximumPacketSize = 1024 * 1024;
        m_host->maximumWaitingData = 4 * 1024 * 1024;
        m_host->intercept = &EnetLink::Intercept; // direct datagrams from other clients
        m_peer = enet_host_connect(m_host, &address, proto::kChannelCount, proto::kMagic);
        if (!m_peer) {
            enet_host_destroy(m_host);
            m_host = nullptr;
            error = "cannot start the connection";
            return false;
        }
        char ip[64] = {};
        enet_address_get_host_ip(&address, ip, sizeof(ip));
        m_describe = host + ":" + std::to_string(port) + (host != ip ? std::string(" (") + ip + ")" : "");
        m_stop = false;
        m_thread = std::thread([this] { Run(); });
        return true;
    }

    bool Connected() const override { return m_connected; }
    bool Lost() const override { return m_lost; }

    void Send(proto::Channel channel, Bytes &&data) override
    {
        std::lock_guard<std::mutex> lock(m_lock);
        if (m_out.size() < 4096) // never grow without bound if the thread is stuck
            m_out.push_back(Packet{channel, std::move(data)});
    }

    bool Poll(Packet &out) override
    {
        std::lock_guard<std::mutex> lock(m_lock);
        if (m_in.empty())
            return false;
        out = std::move(m_in.front());
        m_in.pop_front();
        return true;
    }

    void Close() override
    {
        if (m_thread.joinable()) {
            m_stop = true;
            m_thread.join();
        }
    }

    std::string Describe() const override { return m_describe.empty() ? m_address : m_describe; }

    DirectPaths *Direct() override { return &m_direct; }

    void SendRaw(uint32_t address, uint16_t port, Bytes &&data) override
    {
        QueueRaw(address, port, std::move(data));
    }

    bool PollRaw(RawDatagram &out) override
    {
        std::lock_guard<std::mutex> lock(m_lock);
        if (m_rawIn.empty())
            return false;
        out = std::move(m_rawIn.front());
        m_rawIn.pop_front();
        return true;
    }

    uint16_t LocalPort() const override { return m_localPort; }
    std::vector<uint32_t> LocalAddresses() const override { return PrivateIPv4Addresses(); }
    void SetRawBlocked(bool blocked) override { m_rawBlocked = blocked; }
    void SetRawDelay(uint32_t ms) override { m_rawDelayMs = ms; }

private:
    struct OutDatagram {
        uint32_t address = 0;
        uint16_t port = 0;
        Bytes data;
        int64_t due = 0;
    };

    static int64_t NowMs()
    {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }

    void QueueRaw(uint32_t address, uint16_t port, Bytes &&data)
    {
        std::lock_guard<std::mutex> lock(m_lock);
        if (m_rawOut.size() < 1024)
            m_rawOut.push_back(OutDatagram{address, port, std::move(data), NowMs() + int64_t(m_rawDelayMs)});
    }

    // Network thread: sends a datagram now (or holds it back in tests).
    void SendRawNow(uint32_t address, uint16_t port, Bytes &&data)
    {
        if (m_rawBlocked)
            return;
        if (m_rawDelayMs) {
            QueueRaw(address, port, std::move(data));
            return;
        }
        ENetAddress to = {};
        to.host = address;
        to.port = port;
        ENetBuffer buffer;
        buffer.data = data.data();
        buffer.dataLength = data.size();
        enet_socket_send(m_host->socket, &to, &buffer, 1);
    }

    // The connection to the server as the direct paths compare with it.
    DirectPaths::ServerLink Server() const
    {
        DirectPaths::ServerLink link;
        if (m_peer && m_connected) {
            link.rttMs = uint16_t(std::min<enet_uint32>(m_peer->roundTripTime, 65535));
            link.lossPercent = uint8_t(uint64_t(m_peer->packetLoss) * 100 / ENET_PEER_PACKET_LOSS_SCALE);
        }
        return link;
    }

    DirectPaths::SendFn Sender()
    {
        return [this](uint32_t address, uint16_t port, Bytes &&data) { SendRawNow(address, port, std::move(data)); };
    }

    // Called by ENet for every datagram it receives (in this link's thread):
    // direct datagrams are taken out before ENet sees them; probes are
    // answered right here, game data goes to the session.
    static int Intercept(ENetHost *host, ENetEvent *)
    {
        EnetLink *self = t_link;
        if (!self || host->receivedDataLength < sizeof(proto::kDirectMagic) ||
            memcmp(host->receivedData, proto::kDirectMagic, sizeof(proto::kDirectMagic)) != 0)
            return 0;
        if (self->m_rawBlocked || host->receivedDataLength > 2 * proto::kMaxGameMessage)
            return 1;
        uint32_t from = 0;
        Bytes body;
        if (self->m_direct.OnDatagram(host->receivedData, host->receivedDataLength, host->receivedAddress.host,
                                      host->receivedAddress.port, NowMs(), self->Server(), self->Sender(), from,
                                      body)) {
            std::lock_guard<std::mutex> lock(self->m_lock);
            if (self->m_rawIn.size() < 1024)
                self->m_rawIn.push_back(RawDatagram{from, std::move(body)});
        }
        return 1;
    }

    void Flush()
    {
        std::deque<Packet> out;
        std::deque<OutDatagram> raw;
        int64_t now = NowMs();
        {
            std::lock_guard<std::mutex> lock(m_lock);
            out.swap(m_out);
            // datagrams that are due (all of them, unless a test holds them back)
            while (!m_rawOut.empty() && m_rawOut.front().due <= now) {
                raw.push_back(std::move(m_rawOut.front()));
                m_rawOut.pop_front();
            }
        }
        for (OutDatagram &d : raw) {
            if (m_rawBlocked)
                continue;
            ENetAddress to = {};
            to.host = d.address;
            to.port = d.port;
            ENetBuffer buffer;
            buffer.data = d.data.data();
            buffer.dataLength = d.data.size();
            enet_socket_send(m_host->socket, &to, &buffer, 1);
        }
        for (Packet &p : out) {
            enet_uint32 flags = p.channel == proto::kReliable ? ENET_PACKET_FLAG_RELIABLE : ENET_PACKET_FLAG_UNSEQUENCED;
            ENetPacket *packet = enet_packet_create(p.data.data(), p.data.size(), flags);
            if (packet && enet_peer_send(m_peer, p.channel, packet) != 0)
                enet_packet_destroy(packet);
        }
    }

    void Handle(const ENetEvent &event)
    {
        switch (event.type) {
        case ENET_EVENT_TYPE_CONNECT:
            m_connected = true;
            break;
        case ENET_EVENT_TYPE_DISCONNECT:
            m_connected = false;
            m_lost = true;
            break;
        case ENET_EVENT_TYPE_RECEIVE: {
            Packet p;
            p.channel = event.channelID == proto::kUnreliable ? proto::kUnreliable : proto::kReliable;
            p.data.assign(event.packet->data, event.packet->data + event.packet->dataLength);
            enet_packet_destroy(event.packet);
            std::lock_guard<std::mutex> lock(m_lock);
            if (m_in.size() < 65536)
                m_in.push_back(std::move(p));
            break;
        }
        default:
            break;
        }
    }

    void Run()
    {
        t_link = this;
        while (!m_stop && !m_lost) {
            if (m_connected) {
                if (!m_localPort) {
                    ENetAddress local = {};
                    if (enet_socket_get_address(m_host->socket, &local) == 0)
                        m_localPort = local.port;
                }
                Flush();
                m_direct.Tick(NowMs(), Server(), Sender());
            }
            ENetEvent event;
            int r = enet_host_service(m_host, &event, 2);
            while (r > 0) {
                Handle(event);
                r = enet_host_check_events(m_host, &event);
            }
            if (r < 0)
                m_lost = true;
        }
        // Leaving: send what is queued (e.g. LeaveRoom), then disconnect politely.
        if (m_connected && !m_lost) {
            Flush();
            enet_peer_disconnect_later(m_peer, 0);
            auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
            ENetEvent event;
            while (std::chrono::steady_clock::now() < deadline && enet_host_service(m_host, &event, 10) >= 0) {
                if (event.type == ENET_EVENT_TYPE_DISCONNECT)
                    break;
                if (event.type == ENET_EVENT_TYPE_RECEIVE)
                    enet_packet_destroy(event.packet);
            }
        }
        enet_peer_reset(m_peer);
        enet_host_destroy(m_host);
        m_host = nullptr;
        m_peer = nullptr;
        m_connected = false;
        m_lost = true;
    }

    std::string m_address;
    std::string m_describe;
    ENetHost *m_host = nullptr;
    ENetPeer *m_peer = nullptr;
    std::thread m_thread;
    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_connected{false};
    std::atomic<bool> m_lost{false};
    std::mutex m_lock;
    std::deque<Packet> m_out;
    std::deque<Packet> m_in;
    std::deque<OutDatagram> m_rawOut;
    std::deque<RawDatagram> m_rawIn;
    DirectPaths m_direct;
    std::atomic<uint32_t> m_rawDelayMs{0};
    std::atomic<uint16_t> m_localPort{0};
    std::atomic<bool> m_rawBlocked{false};
};

} // namespace

std::unique_ptr<Link> NewEnetLink(const std::string &address)
{
    return std::unique_ptr<Link>(new EnetLink(address));
}

} // namespace cmr2
