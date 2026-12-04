// Direct connections between players (protocol.h: DirectHello / PeerAddress /
// DataSkip): real ENet server and clients on 127.0.0.1.
//   1. two clients in a room reach each other directly; car states go directly,
//      reliable messages through the server; a client that does not want direct
//      connections gets everything through the server, each message once;
//   2. a forged direct datagram (wrong key) is ignored;
//   3. the direct path stops working -> back through the server, then back again;
//      a direct path slower than the server is not used; a game that does not
//      poll for a while (loading) keeps its direct paths;
//   4. leaving the room closes the direct connection;
//   5. a server with direct connections off: everything through the server.
#include "client_session.h"
#include "enet_link.h"
#include "enet_server.h"

#include <enet/enet.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <mutex>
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

// The server in its own thread, with a copy of its state for the checks.
struct TestServer {
    std::thread thread;
    std::atomic<bool> stop{false}, started{false}, ok{false};
    std::mutex lock;
    ServerState state;

    TestServer(uint16_t port, ServerConfig config)
    {
        thread = std::thread([this, port, config] {
            EnetServer server(config, [](const std::string &line) { printf("     server: %s\n", line.c_str()); });
            std::string error;
            ok = server.Start("127.0.0.1", port, error);
            started = true;
            auto last = std::chrono::steady_clock::now();
            while (!stop && ok) {
                server.Service(2);
                if (std::chrono::steady_clock::now() - last > std::chrono::milliseconds(100)) {
                    last = std::chrono::steady_clock::now();
                    ServerState s;
                    server.Describe(s);
                    std::lock_guard<std::mutex> l(lock);
                    state = s;
                }
            }
            server.Stop();
        });
        while (!started)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ~TestServer()
    {
        stop = true;
        thread.join();
    }
    ServerState::Client Client(uint32_t id)
    {
        std::lock_guard<std::mutex> l(lock);
        for (const ServerState::Client &c : state.clients)
            if (c.id == id)
                return c;
        return ServerState::Client();
    }
};

static void PollAll(std::initializer_list<ClientSession *> clients, int ms)
{
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    do {
        for (ClientSession *c : clients)
            c->Poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    } while (std::chrono::steady_clock::now() < end);
}

static bool WaitUntil(std::initializer_list<ClientSession *> clients, int ms, const std::function<bool()> &done)
{
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        for (ClientSession *c : clients)
            c->Poll();
        if (done())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}

// Unreliable 32-byte car states in the session's queue (events dropped).
static int TakeCarStates(ClientSession &s, uint8_t tag)
{
    int n = 0;
    while (s.HasEvents()) {
        const Event &e = s.FrontEvent();
        if (e.type == Event::Data && !e.guaranteed && e.data.size() == 32 && e.data[1] == tag)
            ++n;
        s.PopEvent();
    }
    return n;
}

static void SendCarStates(ClientSession &s, uint32_t from, uint8_t tag, int count)
{
    for (int i = 0; i < count; ++i) {
        uint8_t car[32] = {0x0B, tag, uint8_t(i)};
        s.SendData(from, 0, false, car, sizeof(car));
    }
}

int main()
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::string error;
    proto::SessionDesc desc;
    desc.flags = 0x2044;
    desc.application = App();
    desc.maxPlayers = 6;
    desc.name = "Bez posrednika";

    {
        TestServer server(28775, ServerConfig());
        CHECK(server.ok, "server listens on 127.0.0.1:28775");
        std::string address = "127.0.0.1:28775";
        ClientSession a(NewEnetLink(address), proto::ClientKind::Test, App());
        ClientSession b(NewEnetLink(address), proto::ClientKind::Test, App());
        ClientSession c(NewEnetLink(address), proto::ClientKind::Test, App());
        a.SetLog([](const std::string &l) { printf("     A: %s\n", l.c_str()); });
        b.SetLog([](const std::string &l) { printf("     B: %s\n", l.c_str()); });
        c.EnableDirect(false); // e.g. [net] direct=0 in cmr2net.ini
        CHECK(a.Connect(3000, error) == Result::Ok && b.Connect(3000, error) == Result::Ok &&
                  c.Connect(3000, error) == Result::Ok,
              "three clients connect (C without direct connections)");
        uint32_t pa = 0, pb = 0, pc = 0;
        CHECK(a.CreateRoom(desc, 3000) == Result::Ok && a.CreatePlayer("A", "", Bytes(16, 1), 3000, pa) == Result::Ok,
              "A hosts");
        b.WaitForRooms(3000);
        Guid instance = b.Rooms().empty() ? Guid() : b.Rooms()[0].instance;
        CHECK(b.JoinRoom(instance, "", 3000) == Result::Ok && b.CreatePlayer("B", "", Bytes(16, 2), 3000, pb) == Result::Ok,
              "B joins");
        CHECK(c.JoinRoom(instance, "", 3000) == Result::Ok && c.CreatePlayer("C", "", Bytes(16, 3), 3000, pc) == Result::Ok,
              "C joins");

        // 1. direct between A and B
        auto t0 = std::chrono::steady_clock::now();
        bool direct = WaitUntil({&a, &b, &c}, 3000, [&] { return a.IsDirect(b.ClientId()) && b.IsDirect(a.ClientId()); });
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        CHECK(direct, "A and B reach each other directly (in %lld ms)", (long long)ms);
        CHECK(!a.IsDirect(c.ClientId()) && !b.IsDirect(c.ClientId()) && c.DirectPeers() == 0,
              "no direct connection with C (it did not ask for one)");
        PollAll({&a, &b, &c}, 300);
        TakeCarStates(a, 0);
        TakeCarStates(b, 0);
        TakeCarStates(c, 0);

        DirectStats before = b.Direct();
        uint64_t aSent = a.Direct().sent;
        SendCarStates(a, pa, 1, 30);
        PollAll({&a, &b, &c}, 400);
        int atB = TakeCarStates(b, 1), atC = TakeCarStates(c, 1);
        CHECK(atB >= 28 && atB <= 30 && b.Direct().received - before.received == uint64_t(atB),
              "B gets A's car states directly, each once (%d of 30)", atB);
        CHECK(atC >= 28 && atC <= 30, "C gets them through the server, each once (%d of 30)", atC);
        CHECK(a.Direct().sent - aSent == 30, "A sent 30 directly (to B only)");

        uint8_t setup[452] = {3};
        setup[4] = 8; // game mode (the message filter checks it)
        before = b.Direct();
        a.SendData(pa, 0, true, setup, sizeof(setup));
        bool got = WaitUntil({&a, &b, &c}, 1000, [&] {
            return b.HasEvents() && b.FrontEvent().type == Event::Data && b.FrontEvent().guaranteed;
        });
        CHECK(got && b.Direct().received == before.received, "guaranteed messages still go through the server");
        TakeCarStates(b, 0);

        SendCarStates(c, pc, 2, 20);
        PollAll({&a, &b, &c}, 400);
        int fromC = TakeCarStates(a, 2);
        CHECK(fromC >= 18, "A gets C's car states through the server (%d of 20)", fromC);

        WaitUntil({&a, &b, &c}, 1500, [&] { return server.Client(a.ClientId()).directPeers == 1; });
        ServerState::Client sa = server.Client(a.ClientId());
        CHECK(sa.directCapable && sa.roomPeers == 2 && sa.directPeers == 1 && sa.relayed,
              "server window: A direct with 1 of 2 machines");

        // With C gone, A reaches everyone directly; the server still sees the race.
        c.LeaveRoom();
        PollAll({&a, &b, &c}, 1200);
        TakeCarStates(b, 0);
        for (int i = 0; i < 40; ++i) {
            SendCarStates(a, pa, 5, 1);
            PollAll({&a, &b}, 25);
        }
        int atB5 = TakeCarStates(b, 5);
        WaitUntil({&a, &b}, 300, [] { return false; });
        bool racing = false;
        {
            std::lock_guard<std::mutex> l(server.lock);
            for (const ServerState::Room &r : server.state.rooms)
                racing |= r.racing;
        }
        CHECK(atB5 >= 38 && racing, "all direct: B gets %d of 40, the server still shows the stage in progress", atB5);

        // 2. a forged datagram (right ids, wrong key) to B's socket
        {
            ENetSocket sock = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
            Writer w;
            w.Raw(proto::kDirectMagic, 4);
            w.U8(3); // data
            w.U32(a.ClientId());
            w.U32(b.ClientId());
            w.U32(0x12345678);
            w.U32(0x9ABCDEF0);
            w.U32(pa);
            w.U32(0);
            uint8_t car[32] = {0x0B, 7};
            w.Blob(car, 32);
            ENetAddress to = {};
            enet_address_set_host(&to, "127.0.0.1");
            to.port = b.GetLink().LocalPort();
            ENetBuffer buffer;
            buffer.data = w.Out().data();
            buffer.dataLength = w.Out().size();
            for (int i = 0; i < 5; ++i)
                enet_socket_send(sock, &to, &buffer, 1);
            enet_socket_destroy(sock);
            PollAll({&a, &b, &c}, 300);
            CHECK(to.port != 0 && TakeCarStates(b, 7) == 0, "a direct datagram with a wrong key is ignored");
        }

        // 3. the routers stop passing direct datagrams
        a.GetLink().SetRawBlocked(true);
        b.GetLink().SetRawBlocked(true);
        t0 = std::chrono::steady_clock::now();
        bool fellBack = WaitUntil({&a, &b, &c}, 12000, [&] { return !a.IsDirect(b.ClientId()) && !b.IsDirect(a.ClientId()); });
        ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        CHECK(fellBack, "direct path gone: both back on the server after %lld ms", (long long)ms);
        TakeCarStates(b, 0);
        SendCarStates(a, pa, 3, 20);
        PollAll({&a, &b, &c}, 400);
        int relayed = TakeCarStates(b, 3);
        CHECK(relayed >= 18, "car states reach B through the server again (%d of 20)", relayed);
        a.GetLink().SetRawBlocked(false);
        b.GetLink().SetRawBlocked(false);
        CHECK(WaitUntil({&a, &b, &c}, 15000, [&] { return a.IsDirect(b.ClientId()) && b.IsDirect(a.ClientId()); }),
              "direct again once datagrams pass");

        // 3b. a slow direct path (held back 60 ms each way): the server is faster
        a.GetLink().SetRawDelay(60);
        b.GetLink().SetRawDelay(60);
        t0 = std::chrono::steady_clock::now();
        bool viaServer = WaitUntil({&a, &b, &c}, 8000, [&] { return !a.IsDirect(b.ClientId()) && !b.IsDirect(a.ClientId()); });
        ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        CHECK(viaServer, "direct path 120 ms slower: both use the server after %lld ms", (long long)ms);
        for (const DirectPaths::PeerInfo &p : a.GetLink().Direct()->Peers())
            if (p.client == b.ClientId())
                printf("     A -> B: directly %u ms, through the server %u ms, reachable %d\n", p.directRttMs,
                       p.serverRttMs, int(p.reachable));
        TakeCarStates(b, 0);
        before = b.Direct();
        SendCarStates(a, pa, 6, 20);
        PollAll({&a, &b, &c}, 400);
        int slowCase = TakeCarStates(b, 6);
        CHECK(slowCase >= 18 && b.Direct().received == before.received,
              "car states go through the faster server (%d of 20, none directly)", slowCase);
        WaitUntil({&a, &b, &c}, 1500, [&] { return server.Client(a.ClientId()).fasterViaServer == 1; });
        CHECK(server.Client(a.ClientId()).fasterViaServer == 1, "server window: A through the server, faster");
        a.GetLink().SetRawDelay(0);
        b.GetLink().SetRawDelay(0);
        t0 = std::chrono::steady_clock::now();
        CHECK(WaitUntil({&a, &b, &c}, 25000, [&] { return a.IsDirect(b.ClientId()) && b.IsDirect(a.ClientId()); }),
              "direct is fast again: used again after %lld ms",
              (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());

        // 3c. A's game does not look at the network for 12 s (loading a stage):
        // its network thread keeps the direct path alive.
        bool stayed = true;
        auto end = std::chrono::steady_clock::now() + std::chrono::seconds(12);
        while (std::chrono::steady_clock::now() < end) {
            b.Poll();
            c.Poll();
            stayed &= b.IsDirect(a.ClientId());
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        a.Poll();
        CHECK(stayed && a.IsDirect(b.ClientId()), "12 s without polling on A: the direct path stays up");

        // 4. B leaves
        b.LeaveRoom();
        CHECK(WaitUntil({&a, &b, &c}, 2000, [&] { return a.DirectPeers() == 0; }),
              "B left the room: A's direct connection closed (PeerGone)");
    }

    // 5. a server that keeps everything to itself
    {
        ServerConfig config;
        config.directConnections = false;
        TestServer server(28776, config);
        std::string address = "127.0.0.1:28776";
        ClientSession a(NewEnetLink(address), proto::ClientKind::Test, App());
        ClientSession b(NewEnetLink(address), proto::ClientKind::Test, App());
        a.Connect(3000, error);
        b.Connect(3000, error);
        uint32_t pa = 0, pb = 0;
        a.CreateRoom(desc, 3000);
        a.CreatePlayer("A", "", Bytes(16, 1), 3000, pa);
        b.WaitForRooms(3000);
        b.JoinRoom(b.Rooms().empty() ? Guid() : b.Rooms()[0].instance, "", 3000);
        b.CreatePlayer("B", "", Bytes(16, 2), 3000, pb);
        PollAll({&a, &b}, 1500);
        TakeCarStates(b, 0);
        SendCarStates(a, pa, 4, 20);
        PollAll({&a, &b}, 400);
        int n = TakeCarStates(b, 4);
        CHECK(a.DirectPeers() == 0 && b.Direct().received == 0 && n >= 18,
              "server with direct connections off: all through it (%d of 20)", n);
    }

    printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}
