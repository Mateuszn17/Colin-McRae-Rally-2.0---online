// Client sessions against a real ENet server on 127.0.0.1 (the server runs in
// a thread of this process, as cmr2-server.exe runs it).
#include "client_session.h"
#include "enet_link.h"
#include "enet_server.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <cstdio>
#include <string>
#include <thread>

using namespace cmr2;

static int g_failures = 0;
#define CHECK(cond, ...)                                                                                               \
    do {                                                                                                               \
        bool checkOk_ = (cond); /* once: the conditions send requests */                                             \
        printf(checkOk_ ? "ok   " : "FAIL ");                                                                          \
        printf(__VA_ARGS__);                                                                                           \
        printf("\n");                                                                                                  \
        if (!checkOk_)                                                                                                 \
            ++g_failures;                                                                                              \
    } while (0)

static const uint16_t kPort = 28790;

static Guid App()
{
    Guid g;
    g.b[0] = 0x87;
    return g;
}

static bool NextEvent(ClientSession &s, Event &out, int waitMs = 2000)
{
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(waitMs);
    while (std::chrono::steady_clock::now() < deadline) {
        s.Poll();
        if (s.HasEvents()) {
            out = s.FrontEvent();
            s.PopEvent();
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}

int main()
{
    setvbuf(stdout, nullptr, _IONBF, 0);

    std::string host;
    uint16_t port = 0;
    CHECK(ParseServerAddress("192.168.1.10", host, port) && host == "192.168.1.10" && port == kDefaultServerPort,
          "address without port -> default port %u", unsigned(kDefaultServerPort));
    CHECK(ParseServerAddress(" serwer.example.com:28701 ", host, port) && host == "serwer.example.com" && port == 28701,
          "name with port, spaces ignored");
    CHECK(!ParseServerAddress("1.2.3.4:99999", host, port) && !ParseServerAddress("", host, port) &&
              !ParseServerAddress("a:b:c", host, port),
          "bad addresses refused");

    std::atomic<bool> stop{false}, started{false}, ok{false};
    std::thread serverThread([&] {
        EnetServer server(ServerConfig(), [](const std::string &line) { printf("     server: %s\n", line.c_str()); });
        std::string error;
        ok = server.Start("127.0.0.1", kPort, error);
        if (!ok)
            printf("     server start failed: %s\n", error.c_str());
        started = true;
        while (!stop && ok)
            server.Service(2);
        server.Stop();
    });
    while (!started)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(ok, "server listens on 127.0.0.1:%u", unsigned(kPort));

    std::string address = "127.0.0.1:" + std::to_string(kPort);
    std::string error;
    {
        ClientSession nobody(NewEnetLink("127.0.0.1:28799"), proto::ClientKind::Test, App());
        auto t0 = std::chrono::steady_clock::now();
        Result r = nobody.Connect(1500, error);
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        CHECK(r == Result::Timeout || r == Result::ConnectionLost, "no server on the port: fails in %lld ms (%s)",
              (long long)ms, error.c_str());
    }

    auto owner = std::make_unique<ClientSession>(NewEnetLink(address), proto::ClientKind::Test, App());
    ClientSession &a = *owner;
    ClientSession b(NewEnetLink(address), proto::ClientKind::Test, App());
    CHECK(a.Connect(3000, error) == Result::Ok, "client A connects (%s)", a.GetLink().Describe().c_str());
    CHECK(b.Connect(3000, error) == Result::Ok, "client B connects");

    proto::SessionDesc desc;
    desc.flags = 0x2044;
    desc.application = App();
    desc.maxPlayers = 6;
    desc.name = "Gra";
    desc.password = "tajne";
    CHECK(a.CreateRoom(desc, 3000) == Result::Ok, "A creates a room with a password");
    uint32_t pa = 0, pb = 0;
    CHECK(a.CreatePlayer("A", "A", Bytes(16, 1), 3000, pa) == Result::Ok, "A creates its player");

    CHECK(b.WaitForRooms(3000) == Result::Ok && b.Rooms().size() == 1 && b.Rooms()[0].name == "Gra",
          "B lists the room over UDP");
    Guid instance = b.Rooms().empty() ? Guid() : b.Rooms()[0].instance;
    CHECK(b.JoinRoom(instance, "zle", 3000) == Result::Rejected && b.LastReject() == proto::Reason::WrongPassword,
          "wrong password refused");
    CHECK(b.JoinRoom(instance, "tajne", 3000) == Result::Ok, "B joins");
    CHECK(b.CreatePlayer("B", "B", Bytes(16, 2), 3000, pb) == Result::Ok, "B creates its player");

    Event e;
    CHECK(NextEvent(a, e) && e.type == Event::PlayerAdded && e.player.id == pb, "A gets CREATEPLAYER for B");

    // Reliable 452 bytes and a burst of unreliable car states.
    uint8_t setup[452] = {3};
    setup[4] = 8; // game mode (network modes 8..12; the message filter checks it)
    a.SendData(pa, 0, true, setup, sizeof(setup));
    CHECK(NextEvent(b, e) && e.type == Event::Data && e.data.size() == 452 && e.guaranteed,
          "B receives the guaranteed 452-byte message");
    int sent = 50, received = 0;
    for (int i = 0; i < sent; ++i) {
        uint8_t car[32] = {0x0B, uint8_t(i)};
        b.SendData(pb, 0, false, car, sizeof(car));
    }
    while (NextEvent(a, e, 300))
        if (e.type == Event::Data && !e.guaranteed && e.data.size() == 32)
            ++received;
    CHECK(received >= sent * 9 / 10, "A receives %d of %d unreliable car states over localhost", received, sent);

    // Ordered reliable stream: 100 messages arrive in order.
    for (int i = 0; i < 100; ++i) {
        uint8_t m[2] = {0x06, uint8_t(i)};
        a.SendData(pa, 0, true, m, sizeof(m));
    }
    int inOrder = 0;
    while (inOrder < 100 && NextEvent(b, e))
        if (e.type == Event::Data && e.data.size() == 2 && e.data[1] == inOrder)
            ++inOrder;
        else
            break;
    CHECK(inOrder == 100, "100 guaranteed messages arrive complete and in order (%d)", inOrder);

    // A's game closes DirectPlay (leaves the room and disconnects).
    owner.reset();
    CHECK(NextEvent(b, e) && e.type == Event::PlayerRemoved && e.player.id == pa, "B gets DESTROYPLAYER for A");
    CHECK(NextEvent(b, e) && e.type == Event::Host && b.IsHost(), "then HOST: B is the new host");

    stop = true;
    serverThread.join();
    CHECK(NextEvent(b, e, 3000) && e.type == Event::SessionLost, "server stops: B gets SESSIONLOST");

    printf("%s\n", g_failures ? "FAILED" : "PASSED");
    return g_failures ? 1 : 0;
}
