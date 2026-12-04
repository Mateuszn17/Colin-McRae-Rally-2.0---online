// The bridge between real OpenCMR2 LAN sessions (OpenCMR2's own net::Session,
// GPLv3 copy in third_party/opencmr2-net, standing in for the game) and a real
// CMR2 Online server, with "Windows" players as plain CMR2 Online clients (what
// dinput.dll does for the original game). Everything on 127.0.0.1.
//
//   1. a Windows player hosts, a Mac (OpenCMR2) joins through its bridge;
//   2. a Mac hosts: a Windows player and another Mac join (the game checks
//      the password itself);
//   3. the Windows host leaves: the Mac's game becomes the host, a new Windows
//      player joins it;
//   4. the server goes away: a joined Mac game loses its session.
#include "bridge.h"
#include "client_session.h"
#include "enet_link.h"
#include "enet_server.h"
#include "net/net_session.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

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

static const uint16_t kServerPort = 28860;
static const uint8_t kApp[16] = {0x87, 0x2D, 0xFF, 0x1B, 0xB7, 0x4C, 0xD2, 0x11,
                                 0xB1, 0x4C, 0x00, 0x60, 0x08, 0x4E, 0x01, 0xE0};

static std::string ServerAddress()
{
    return "127.0.0.1:" + std::to_string(kServerPort);
}

static void Sleep(int ms)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

static bool WaitFor(const std::function<bool()> &done, int ms = 5000)
{
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (done())
            return true;
        Sleep(10);
    }
    return done();
}

static void GameLog(const char *format, ...)
{
    (void)format;
}

// ---- runners -----------------------------------------------------------------------------------

struct ServerRunner {
    std::atomic<bool> stop{false}, started{false};
    std::thread thread;
    explicit ServerRunner(const char *tag)
    {
        thread = std::thread([this, tag] {
            EnetServer server(ServerConfig(), [tag](const std::string &line) { printf("     %s: %s\n", tag, line.c_str()); });
            std::string error;
            server.Start("127.0.0.1", kServerPort, error);
            started = true;
            while (!stop)
                server.Service(2);
            server.Stop();
        });
        while (!started)
            Sleep(1);
    }
    ~ServerRunner() { Stop(); }
    void Stop()
    {
        stop = true;
        if (thread.joinable())
            thread.join();
    }
};

struct BridgeRunner {
    std::atomic<bool> stop{false};
    std::thread thread;
    std::unique_ptr<bridge::Bridge> b;
    BridgeRunner(const char *tag, uint16_t port, uint16_t gamePort)
    {
        bridge::Config c;
        c.server = ServerAddress();
        c.port = port;
        c.gamePort = gamePort;
        c.timeoutMs = 3000;
        std::string name = tag;
        c.log = [name](const std::string &line) { printf("     %s: %s\n", name.c_str(), line.c_str()); };
        b = std::make_unique<bridge::Bridge>(c);
        std::string error;
        if (!b->Start(error))
            printf("FAIL bridge start: %s\n", error.c_str());
        thread = std::thread([this] {
            while (!stop)
                b->Step(5);
        });
    }
    ~BridgeRunner()
    {
        stop = true;
        thread.join();
        b->Stop();
    }
};

// An OpenCMR2 game's network layer, searching only at its bridge.
struct Game {
    std::unique_ptr<net::Session> s;
    Game(uint16_t port, uint16_t bridgePort)
    {
        net::Config c;
        c.port = port;
        c.peers = {"127.0.0.1:" + std::to_string(bridgePort)};
        c.broadcast = false;
        c.timeoutMs = 6000;
        c.joinTimeoutMs = 5000;
        c.log = GameLog;
        s = std::make_unique<net::Session>(c);
        s->Start();
    }
};

struct Found {
    std::string name;
    NetSessionDesc desc;
};

static BOOL CollectSession(const NetSessionDesc *d, void *ctx)
{
    auto list = static_cast<std::vector<Found> *>(ctx);
    list->push_back({d->lpszSessionNameA ? d->lpszSessionNameA : "", *d});
    return TRUE;
}

static bool FindSession(Game &g, const std::string &name, NetSessionDesc &out)
{
    NetGuid app;
    std::memcpy(app.bytes, kApp, 16);
    return WaitFor(
        [&] {
            std::vector<Found> list;
            g.s->EnumSessions(&app, CollectSession, &list);
            for (const Found &f : list)
                if (f.name == name) {
                    out = f.desc;
                    return true;
                }
            return false;
        },
        8000);
}

struct GameMsg {
    NetPlayerID from = 0, to = 0;
    std::vector<uint8_t> data;
    DWORD System() const
    {
        DWORD t = 0;
        if (from == NET_ID_SYSTEM && data.size() >= 4)
            std::memcpy(&t, data.data(), 4);
        return t;
    }
    std::string CreatedName() const
    {
        if (System() != NET_SYS_CREATEPLAYER || data.size() < sizeof(NetMsgCreatePlayer))
            return "";
        NetMsgCreatePlayer m;
        std::memcpy(&m, data.data(), sizeof(m));
        return m.dpnName.lpszShortNameA ? m.dpnName.lpszShortNameA : "";
    }
};

// Drains the game's messages for a while; stops early when `until` is true.
static std::vector<GameMsg> Drain(Game &g, int ms, const std::function<bool(const GameMsg &)> &until = nullptr)
{
    std::vector<GameMsg> out;
    WaitFor(
        [&] {
            for (;;) {
                std::vector<uint8_t> buffer(4096);
                DWORD size = DWORD(buffer.size());
                GameMsg m;
                if (g.s->Receive(&m.from, &m.to, buffer.data(), &size) != NET_OK)
                    break;
                buffer.resize(size);
                m.data = buffer;
                out.push_back(m);
                if (until && until(m))
                    return true;
            }
            return false;
        },
        ms);
    return out;
}

static NetSessionDesc HostDesc(const char *name, const char *password)
{
    NetSessionDesc d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = 0x2044; // as CMR2 sets it (MIGRATEHOST among them)
    std::memcpy(d.guidApplication.bytes, kApp, 16);
    d.dwMaxPlayers = 8;
    d.dwUser1 = 8; // game mode
    d.lpszSessionNameA = const_cast<char *>(name);
    d.lpszPasswordA = const_cast<char *>(password);
    return d;
}

static NetPlayerID AddPlayer(Game &g, const char *name)
{
    NetName n = {sizeof(NetName), 0, const_cast<char *>(name), const_cast<char *>(name)};
    uint8_t data[16] = {1, 0, 0, 0, 0xE0};
    NetPlayerID id = 0;
    g.s->CreatePlayer(&id, &n, data, sizeof(data));
    return id;
}

static std::unique_ptr<ClientSession> Windows()
{
    Guid app;
    std::memcpy(app.b, kApp, 16);
    auto c = std::make_unique<ClientSession>(NewEnetLink(ServerAddress()), proto::ClientKind::OriginalGame, app);
    std::string error;
    c->Connect(3000, error);
    return c;
}

static bool WindowsGets(ClientSession &c, const std::function<bool(const Event &)> &match, int ms = 3000)
{
    return WaitFor(
        [&] {
            c.Poll();
            while (c.HasEvents()) {
                Event e = c.FrontEvent();
                c.PopEvent();
                if (match(e))
                    return true;
            }
            return false;
        },
        ms);
}

static const proto::SessionDesc *RoomNamed(ClientSession &c, const std::string &name)
{
    c.WaitForRooms(2000);
    for (const proto::SessionDesc &r : c.Rooms())
        if (r.name == name)
            return &r;
    return nullptr;
}

int main()
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    auto server = std::make_unique<ServerRunner>("server");
    uint8_t car[32] = {0x0B, 0, 7};
    uint8_t carClass[2] = {0x06, 3};

    // ---- 1. Windows hosts, a Mac joins -------------------------------------------------
    printf("-- 1. Windows player hosts, OpenCMR2 joins through its bridge\n");
    auto w = Windows();
    proto::SessionDesc room;
    room.flags = 0x2044;
    std::memcpy(room.application.b, kApp, 16);
    room.maxPlayers = 8;
    room.name = "Rajd W";
    room.password = "tajne";
    room.user[0] = 8;
    uint32_t wPlayer = 0;
    CHECK(w->CreateRoom(room, 3000) == Result::Ok && w->CreatePlayer("Windows", "", Bytes(16, 1), 3000, wPlayer) ==
                                                         Result::Ok,
          "Windows player hosts \"Rajd W\" with a password");

    auto bridgeA = std::make_unique<BridgeRunner>("bridgeA", 28651, 28621);
    Game a(28621, 28651);
    NetSessionDesc found = {};
    CHECK(FindSession(a, "Rajd W", found), "OpenCMR2 A sees the room in its game list");
    CHECK((found.dwFlags & 0x400) != 0, "... marked as needing a password");
    NetSessionDesc join = found;
    join.lpszPasswordA = const_cast<char *>("zle");
    HRESULT hr = a.s->Open(&join, NET_OPEN_JOIN);
    CHECK(hr == NET_ERR_INVALIDPASSWORD, "wrong password: NET_ERR_INVALIDPASSWORD (%08X)", unsigned(hr));
    join.lpszPasswordA = const_cast<char *>("tajne");
    hr = a.s->Open(&join, NET_OPEN_JOIN);
    CHECK(hr == NET_OK, "right password: joined (%08X)", unsigned(hr));
    NetPlayerID aPlayer = AddPlayer(a, "MacA");
    CHECK(WindowsGets(*w, [](const Event &e) { return e.type == Event::PlayerAdded && e.player.shortName == "MacA"; }),
          "Windows host sees the Mac's player");
    int players = 0;
    a.s->EnumPlayers([](NetPlayerID, const NetName *, void *ctx) -> BOOL { ++*static_cast<int *>(ctx); return TRUE; },
                     &players);
    CHECK(players == 2, "the Mac's game lists both players (%d)", players);

    w->SendData(wPlayer, 0, false, car, sizeof(car));
    auto msgs = Drain(a, 3000, [](const GameMsg &m) { return m.from != 0 && m.data.size() == 32; });
    CHECK(!msgs.empty() && msgs.back().from != 0 && msgs.back().data.size() == 32 && msgs.back().data[0] == 0x0B,
          "Windows car state reaches the Mac's game");
    a.s->Send(aPlayer, NET_ID_ALL, TRUE, carClass, sizeof(carClass));
    CHECK(WindowsGets(*w, [](const Event &e) { return e.type == Event::Data && e.data.size() == 2 && e.data[0] == 6; }),
          "the Mac's message reaches the Windows host");

    // ---- 2. a Mac hosts ---------------------------------------------------------------
    printf("-- 2. OpenCMR2 hosts; a Windows player and another OpenCMR2 join\n");
    auto bridgeB = std::make_unique<BridgeRunner>("bridgeB", 28652, 28622);
    Game b(28622, 28652);
    NetSessionDesc hostDesc = HostDesc("Rajd Mac", "abc");
    CHECK(b.s->Open(&hostDesc, NET_OPEN_CREATE) == NET_OK, "OpenCMR2 B hosts \"Rajd Mac\" (password abc)");
    NetPlayerID bPlayer = AddPlayer(b, "MacB");
    auto w2 = Windows();
    const proto::SessionDesc *macRoom = nullptr;
    WaitFor([&] { return (macRoom = RoomNamed(*w2, "Rajd Mac")) != nullptr; }, 6000);
    CHECK(macRoom && (macRoom->flags & proto::kSessionPasswordRequired), "the room is on the server, with a password");
    Guid macInstance = macRoom ? macRoom->instance : Guid();
    CHECK(w2->JoinRoom(macInstance, "zle", 4000) == Result::Rejected && w2->LastReject() == proto::Reason::WrongPassword,
          "Windows with a wrong password: the Mac's game refuses");
    CHECK(w2->JoinRoom(macInstance, "abc", 4000) == Result::Ok, "Windows with the right password: in");
    bool seesHost = false;
    for (const auto &p : w2->Players())
        seesHost |= p.shortName == "MacB";
    CHECK(seesHost, "Windows sees the Mac host's player on joining");
    uint32_t w2Player = 0;
    w2->CreatePlayer("Windows2", "", Bytes(16, 2), 3000, w2Player);
    msgs = Drain(b, 3000, [](const GameMsg &m) { return m.CreatedName() == "Windows2"; });
    CHECK(!msgs.empty() && msgs.back().CreatedName() == "Windows2", "the Mac host's game gets CREATEPLAYER \"Windows2\"");
    w2->SendData(w2Player, 0, false, car, sizeof(car));
    msgs = Drain(b, 3000, [](const GameMsg &m) { return m.from != 0 && m.data.size() == 32; });
    CHECK(!msgs.empty() && msgs.back().data.size() == 32, "Windows car state reaches the Mac host");
    b.s->Send(bPlayer, NET_ID_ALL, FALSE, car, sizeof(car));
    CHECK(WindowsGets(*w2, [](const Event &e) { return e.type == Event::Data && e.data.size() == 32; }),
          "the Mac host's car state reaches Windows");

    auto bridgeC = std::make_unique<BridgeRunner>("bridgeC", 28653, 28623);
    Game c(28623, 28653);
    CHECK(FindSession(c, "Rajd Mac", found), "OpenCMR2 C sees the Mac's room");
    join = found;
    join.lpszPasswordA = const_cast<char *>("abc");
    hr = c.s->Open(&join, NET_OPEN_JOIN);
    CHECK(hr == NET_OK, "OpenCMR2 C joins the Mac's room (%08X)", unsigned(hr));
    NetPlayerID cPlayer = AddPlayer(c, "MacC");
    msgs = Drain(b, 3000, [](const GameMsg &m) { return m.CreatedName() == "MacC"; });
    CHECK(!msgs.empty() && msgs.back().CreatedName() == "MacC", "the Mac host's game gets \"MacC\"");
    c.s->Send(cPlayer, NET_ID_ALL, TRUE, carClass, sizeof(carClass));
    msgs = Drain(b, 3000, [](const GameMsg &m) { return m.from != 0 && m.data.size() == 2; });
    CHECK(!msgs.empty() && msgs.back().data[0] == 6, "Mac C's message reaches Mac B (both through the server)");
    CHECK(WindowsGets(*w2, [](const Event &e) { return e.type == Event::Data && e.data.size() == 2; }),
          "... and Windows");

    // ---- 3. host migration -------------------------------------------------------------
    printf("-- 3. the Windows host leaves room 1: the Mac's game becomes the host\n");
    w->LeaveRoom();
    msgs = Drain(a, 6000, [](const GameMsg &m) { return m.System() == NET_SYS_HOST; });
    CHECK(!msgs.empty() && msgs.back().System() == NET_SYS_HOST, "the Mac's game gets NET_SYS_HOST");
    CHECK(WaitFor([&] { return a.s->IsHost(); }, 3000), "the Mac's game is the host of its session");
    auto w3 = Windows();
    const proto::SessionDesc *room1 = nullptr;
    WaitFor([&] { return (room1 = RoomNamed(*w3, "Rajd W")) != nullptr; }, 4000);
    Sleep(1500); // the game's own migration settles
    CHECK(room1 && w3->JoinRoom(room1->instance, "tajne", 4000) == Result::Ok,
          "a new Windows player joins the room the Mac now hosts");
    uint32_t w3Player = 0;
    w3->CreatePlayer("Windows3", "", Bytes(16, 3), 3000, w3Player);
    msgs = Drain(a, 4000, [](const GameMsg &m) { return m.CreatedName() == "Windows3"; });
    CHECK(!msgs.empty() && msgs.back().CreatedName() == "Windows3", "the Mac host's game gets \"Windows3\"");
    w3->SendData(w3Player, 0, true, carClass, sizeof(carClass));
    msgs = Drain(a, 3000, [](const GameMsg &m) { return m.from != 0 && m.data.size() == 2; });
    CHECK(!msgs.empty(), "Windows3's message reaches the Mac host");

    // ---- 4. the server goes away ---------------------------------------------------------
    printf("-- 4. the server stops\n");
    server->Stop();
    msgs = Drain(c, 15000, [](const GameMsg &m) { return m.System() == NET_SYS_SESSIONLOST; });
    CHECK(!msgs.empty() && msgs.back().System() == NET_SYS_SESSIONLOST, "the joined Mac game gets NET_SYS_SESSIONLOST");

    a.s.reset();
    b.s.reset();
    c.s.reset();
    printf("%s\n", g_failures ? "FAILED" : "PASSED");
    return g_failures ? 1 : 0;
}
