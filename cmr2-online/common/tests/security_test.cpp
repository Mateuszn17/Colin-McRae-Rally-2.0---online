// Protection of a server open to the internet (docs/BEZPIECZENSTWO.md): the
// game message filter, and a real ENet server on 127.0.0.1 against clients that
// misbehave (not a CMR2 Online client, silent, flooding, guessing passwords,
// sending crafted game messages). Each scenario gets its own server, because a
// dropped client's address (127.0.0.1) is blocked for a while.
#include "client_session.h"
#include "enet_link.h"
#include "enet_server.h"
#include "game_messages.h"

#include <enet/enet.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>

using namespace cmr2;

static int g_failures = 0;
#define CHECK(cond, ...)                                                                                               \
    do {                                                                                                               \
        bool checkOk_ = (cond);                                                                                        \
        printf(checkOk_ ? "ok   " : "FAIL ");                                                                          \
        printf(__VA_ARGS__);                                                                                           \
        printf("\n");                                                                                                  \
        if (!checkOk_)                                                                                                 \
            ++g_failures;                                                                                              \
    } while (0)

static Guid App()
{
    Guid g;
    g.b[0] = 0x87;
    return g;
}

// A server in a thread of this process, stopped when the object goes away.
class TestServer {
public:
    TestServer(uint16_t port, ServerConfig config, NetLimits limits) : m_port(port)
    {
        m_thread = std::thread([=] {
            EnetServer server(config, [](const std::string &line) { printf("     server: %s\n", line.c_str()); },
                              limits);
            std::string error;
            m_ok = server.Start("127.0.0.1", port, error);
            m_started = true;
            while (!m_stop && m_ok)
                server.Service(2);
            server.Stop();
        });
        while (!m_started)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ~TestServer()
    {
        m_stop = true;
        m_thread.join();
    }
    bool Ok() const { return m_ok; }
    std::string Address() const { return "127.0.0.1:" + std::to_string(m_port); }

private:
    uint16_t m_port;
    std::thread m_thread;
    std::atomic<bool> m_stop{false}, m_started{false}, m_ok{false};
};

static std::unique_ptr<ClientSession> NewClient(const std::string &address)
{
    return std::make_unique<ClientSession>(NewEnetLink(address), proto::ClientKind::OriginalGame, App());
}

// True when the server has dropped the client within waitMs.
static bool Dropped(ClientSession &s, int waitMs = 3000)
{
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(waitMs);
    while (std::chrono::steady_clock::now() < deadline) {
        s.Poll();
        while (s.HasEvents()) {
            Event e = s.FrontEvent();
            s.PopEvent();
            if (e.type == Event::SessionLost)
                return true;
        }
        if (s.GetLink().Lost())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

// A raw ENet connection (not ClientSession): connect data as given, never says hello.
// Returns: 1 connected and later dropped, 2 connected and still connected, 0 refused.
static int RawConnect(uint16_t port, uint32_t connectData, int stayMs)
{
    EnsureEnet();
    ENetHost *host = enet_host_create(nullptr, 1, proto::kChannelCount, 0, 0);
    ENetAddress address = {};
    enet_address_set_host(&address, "127.0.0.1");
    address.port = port;
    enet_host_connect(host, &address, proto::kChannelCount, connectData);
    bool connected = false, dropped = false;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(stayMs);
    ENetEvent e;
    while (std::chrono::steady_clock::now() < deadline && !dropped) {
        while (enet_host_service(host, &e, 5) > 0) {
            if (e.type == ENET_EVENT_TYPE_CONNECT)
                connected = true;
            else if (e.type == ENET_EVENT_TYPE_DISCONNECT)
                dropped = true;
            else if (e.type == ENET_EVENT_TYPE_RECEIVE)
                enet_packet_destroy(e.packet);
        }
    }
    enet_host_destroy(host);
    return !connected ? 0 : dropped ? 1 : 2;
}

// Connects like a client and sends one huge packet (over the server's ENet limit).
static bool RawBigPacket(uint16_t port, size_t size)
{
    EnsureEnet();
    ENetHost *host = enet_host_create(nullptr, 1, proto::kChannelCount, 0, 0);
    ENetAddress address = {};
    enet_address_set_host(&address, "127.0.0.1");
    address.port = port;
    ENetPeer *peer = enet_host_connect(host, &address, proto::kChannelCount, proto::kMagic);
    bool connected = false;
    ENetEvent e;
    for (int i = 0; i < 400 && !connected; ++i)
        while (enet_host_service(host, &e, 5) > 0)
            connected |= e.type == ENET_EVENT_TYPE_CONNECT;
    if (connected) {
        std::vector<uint8_t> big(size, 0);
        big[0] = uint8_t(proto::Op::Data);
        enet_peer_send(peer, 0, enet_packet_create(big.data(), big.size(), ENET_PACKET_FLAG_RELIABLE));
        for (int i = 0; i < 60; ++i)
            while (enet_host_service(host, &e, 5) > 0)
                if (e.type == ENET_EVENT_TYPE_RECEIVE)
                    enet_packet_destroy(e.packet);
    }
    enet_host_destroy(host);
    return connected;
}

static uint8_t g_setup[452];

static void FilterChecks()
{
    uint8_t chat[0x101] = {0x00};
    std::memcpy(chat + 1, "czesc", 6);
    uint8_t longChat[0x101];
    std::memset(longChat, 'A', sizeof(longChat));
    longChat[0] = 0x00;
    uint8_t split[8] = {0x08, 3};
    uint8_t badSplit[8] = {0x08, 200};
    uint8_t zeroSplit[8] = {0x08, 0};
    uint8_t stage[8] = {0x09, 10};
    uint8_t badStage[8] = {0x09, 11};
    uint8_t car[32] = {0x0B};
    uint8_t ready = 0x07;
    uint8_t unknown[4] = {0x42};
    std::memset(g_setup, 0, sizeof(g_setup));
    g_setup[0] = 0x03;
    g_setup[4] = 9;            // game mode
    g_setup[5] = uint8_t(5 << 4); // stage 5
    uint8_t badMode[452];
    std::memcpy(badMode, g_setup, sizeof(badMode));
    badMode[4] = 0;
    uint8_t badSetupStage[452];
    std::memcpy(badSetupStage, g_setup, sizeof(badSetupStage));
    badSetupStage[5] = uint8_t(15 << 4);

    CHECK(!CheckGameMessage(chat, sizeof(chat), 8) && !CheckGameMessage(split, 8, 8) && !CheckGameMessage(stage, 8, 8) &&
              !CheckGameMessage(car, 32, 8) && !CheckGameMessage(&ready, 1, 8) && !CheckGameMessage(g_setup, 452, 8),
          "filter: the game's own messages pass");
    CHECK(CheckGameMessage(longChat, sizeof(longChat), 8) != nullptr, "filter: chat without an end refused (sprintf)");
    CHECK(CheckGameMessage(badSplit, 8, 8) && CheckGameMessage(zeroSplit, 8, 8) && CheckGameMessage(badStage, 8, 8),
          "filter: split/stage index outside the game's arrays refused");
    CHECK(CheckGameMessage(car, 31, 8) && CheckGameMessage(car, 33, 8) && CheckGameMessage(g_setup, 451, 8),
          "filter: wrong sizes refused");
    CHECK(CheckGameMessage(badMode, 452, 8) && CheckGameMessage(badSetupStage, 452, 8),
          "filter: setup with an unknown game mode / stage refused");
    CHECK(CheckGameMessage(unknown, 4, 8) && CheckGameMessage(nullptr, 0, 8), "filter: unknown types refused");
    uint8_t stageZero[8] = {0x09, 0};
    CHECK(CheckGameMessage(stageZero, 8, 11) && !CheckGameMessage(stageZero, 8, 12),
          "filter: stage index 0 only in mode 12 (where the game ignores it)");
}

int main()
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::string error;
    FilterChecks();

    ServerConfig config;
    config.helloTimeoutMs = 500;
    NetLimits limits;
    limits.blockMs = 3000;
    limits.shortBlockMs = 1500;

    { // Not a CMR2 Online client (wrong connect data), then a silent one.
        TestServer server(28781, config, limits);
        CHECK(server.Ok(), "server 1 started");
        CHECK(RawConnect(28781, 0x12345678, 500) != 2, "wrong connect data: refused");
        CHECK(NewClient(server.Address())->Connect(1500, error) != Result::Ok,
              "same address right after: blocked for a while");
        std::this_thread::sleep_for(std::chrono::milliseconds(1700));
        CHECK(NewClient(server.Address())->Connect(2000, error) == Result::Ok,
              "after the short block: a real client connects");
    }
    {
        TestServer server(28782, config, limits);
        CHECK(RawConnect(28782, proto::kMagic, 2500) == 1, "connected but no hello: dropped after the timeout");
        auto c = NewClient(server.Address());
        CHECK(c->Connect(2000, error) == Result::Ok, "a silent client is not blocked (could be a slow start)");
    }

    { // Flooding.
        TestServer server(28783, config, limits);
        auto a = NewClient(server.Address());
        CHECK(a->Connect(2000, error) == Result::Ok, "flood: client connects");
        for (int i = 0; i < 1500; ++i)
            a->RequestRooms();
        CHECK(Dropped(*a), "flood: 1500 requests at once -> dropped");
        CHECK(NewClient(server.Address())->Connect(1500, error) != Result::Ok, "flood: its address is blocked");
        std::this_thread::sleep_for(std::chrono::milliseconds(3200));
        CHECK(NewClient(server.Address())->Connect(2000, error) == Result::Ok, "flood: block expires");
    }

    { // Password guessing, players per client, names, crafted game messages.
        TestServer server(28784, config, limits);
        auto host = NewClient(server.Address());
        auto guest = NewClient(server.Address());
        auto thief = NewClient(server.Address());
        CHECK(host->Connect(2000, error) == Result::Ok && guest->Connect(2000, error) == Result::Ok &&
                  thief->Connect(2000, error) == Result::Ok,
              "three clients connect");
        proto::SessionDesc desc;
        desc.flags = 0x2044;
        desc.application = App();
        desc.maxPlayers = 8;
        desc.name = "Pokoj";
        desc.password = "tajne";
        uint32_t hostPlayer = 0, guestPlayer = 0, extra = 0;
        CHECK(host->CreateRoom(desc, 2000) == Result::Ok &&
                  host->CreatePlayer("Host\r\nfake log line", "", Bytes(16, 1), 2000, hostPlayer) == Result::Ok,
              "host creates a room and a player");
        CHECK(host->CreatePlayer("Two", "", Bytes(16, 1), 2000, extra) == Result::Ok &&
                  host->CreatePlayer("Three", "", Bytes(16, 1), 2000, extra) == Result::Rejected,
              "at most 2 players per client");

        thief->WaitForRooms(2000);
        Guid instance = thief->Rooms().empty() ? Guid() : thief->Rooms()[0].instance;
        int refused = 0;
        for (int i = 0; i < 4; ++i)
            refused += thief->JoinRoom(instance, "zgaduje" + std::to_string(i), 2000) == Result::Rejected;
        CHECK(refused == 4, "4 wrong passwords: refused, still connected");
        thief->JoinRoom(instance, "zgaduje5", 1000);
        CHECK(Dropped(*thief), "5th wrong password within a minute: dropped");

        CHECK(guest->JoinRoom(instance, "tajne", 2000) == Result::Ok &&
                  guest->CreatePlayer("Guest", "", Bytes(16, 2), 2000, guestPlayer) == Result::Ok,
              "the guest joins with the right password");
        bool cleanName = true;
        for (const auto &p : guest->Players())
            if (p.id == hostPlayer)
                cleanName = p.shortName.find('\r') == std::string::npos && p.shortName.find('\n') == std::string::npos;
        CHECK(cleanName, "control characters removed from names");

        // The host sends a crafted split time (index 200) and then a correct one.
        uint8_t bad[8] = {0x08, 200};
        uint8_t good[8] = {0x08, 2};
        host->SendData(hostPlayer, 0, true, bad, sizeof(bad));
        host->SendData(hostPlayer, 0, true, good, sizeof(good));
        bool gotBad = false, gotGood = false;
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
        while (std::chrono::steady_clock::now() < deadline && !gotGood) {
            guest->Poll();
            while (guest->HasEvents()) {
                Event e = guest->FrontEvent();
                guest->PopEvent();
                if (e.type == Event::Data && e.data.size() == 8)
                    (e.data[1] == 200 ? gotBad : gotGood) = true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(gotGood && !gotBad, "crafted game message not relayed, the correct one is");
        for (int i = 0; i < 25; ++i)
            host->SendData(hostPlayer, 0, true, bad, sizeof(bad));
        CHECK(Dropped(*host), "many crafted game messages: sender dropped");
    }

    { // Oversized packet: ENet refuses it, the server keeps working.
        TestServer server(28785, config, limits);
        CHECK(RawBigPacket(28785, 200 * 1024), "big packet: sent 200 kB in one ENet packet");
        auto b = NewClient(server.Address());
        CHECK(b->Connect(2000, error) == Result::Ok && b->WaitForRooms(2000) == Result::Ok,
              "200 kB packet ignored; the server still answers");
    }

    printf("%s\n", g_failures ? "FAILED" : "PASSED");
    return g_failures ? 1 : 0;
}
