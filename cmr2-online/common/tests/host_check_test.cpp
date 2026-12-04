// "Host checks" rooms (used by the OpenCMR2 bridge): the room's host keeps the
// password and the server asks it (JoinCheck) whether a joining machine may
// come in. Real ENet server on 127.0.0.1, the host answering in its own thread.
#include "client_session.h"
#include "enet_link.h"
#include "enet_server.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <mutex>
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

static const uint16_t kPort = 28788;

static Guid App()
{
    Guid g;
    g.b[0] = 0x87;
    return g;
}

static std::unique_ptr<ClientSession> NewClient()
{
    return std::make_unique<ClientSession>(NewEnetLink("127.0.0.1:" + std::to_string(kPort)),
                                           proto::ClientKind::OpenCMR2, App());
}

int main()
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::atomic<bool> stop{false}, started{false};
    std::thread serverThread([&] {
        ServerConfig config;
        config.joinCheckTimeoutMs = 600;
        EnetServer server(config, [](const std::string &line) { printf("     server: %s\n", line.c_str()); });
        std::string error;
        server.Start("127.0.0.1", kPort, error);
        started = true;
        while (!stop)
            server.Service(2);
        server.Stop();
    });
    while (!started)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));

    std::string error;
    auto host = NewClient();
    CHECK(host->Connect(2000, error) == Result::Ok, "host connects");
    proto::SessionDesc desc;
    desc.flags = 0x2044 | proto::kSessionPasswordRequired;
    desc.application = App();
    desc.maxPlayers = 8;
    desc.name = "Mac";
    desc.password = "ignored";
    CHECK(host->CreateRoom(desc, 2000, true) == Result::Ok && host->Session().password.empty(),
          "host creates a \"host checks\" room (the server keeps no password)");
    uint32_t hostPlayer = 0;
    host->CreatePlayer("Host", "", Bytes(16, 1), 2000, hostPlayer);

    // The host answers join checks in its own thread: "tajne" is the password,
    // "milcz" gets no answer at all.
    std::atomic<bool> hostStop{false};
    std::mutex seenMutex;
    std::vector<std::string> seen; // events the host got, in order
    std::thread hostThread([&] {
        while (!hostStop) {
            host->Poll();
            while (host->HasEvents()) {
                Event e = host->FrontEvent();
                host->PopEvent();
                std::lock_guard<std::mutex> lock(seenMutex);
                if (e.type == Event::JoinCheck) {
                    seen.push_back("check:" + e.password + ":" + std::to_string(e.owner));
                    if (e.password != "milcz")
                        host->AnswerJoin(e.token, e.password == "tajne");
                } else if (e.type == Event::PlayerAdded) {
                    seen.push_back("added:" + e.player.shortName + ":" + std::to_string(e.owner));
                } else if (e.type == Event::MemberLeft) {
                    seen.push_back("left:" + std::to_string(e.owner));
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    });
    auto seenText = [&] {
        std::lock_guard<std::mutex> lock(seenMutex);
        std::string s;
        for (const std::string &x : seen)
            s += x + " ";
        return s;
    };

    auto guest = NewClient();
    CHECK(guest->Connect(2000, error) == Result::Ok && guest->WaitForRooms(2000) == Result::Ok &&
              guest->Rooms().size() == 1,
          "guest lists the room");
    const proto::SessionDesc room = guest->Rooms().empty() ? proto::SessionDesc() : guest->Rooms()[0];
    CHECK((room.flags & proto::kSessionPasswordRequired) != 0, "the room shows \"password required\"");
    CHECK(guest->JoinRoom(room.instance, "zle", 3000) == Result::Rejected &&
              guest->LastReject() == proto::Reason::WrongPassword,
          "wrong password: the host refuses");
    CHECK(guest->JoinRoom(room.instance, "milcz", 3000) == Result::Rejected &&
              guest->LastReject() == proto::Reason::JoinDisabled,
          "the host does not answer: refused after the timeout");
    CHECK(guest->JoinRoom(room.instance, "tajne", 3000) == Result::Ok, "right password: the host accepts");
    uint32_t guestPlayer = 0;
    CHECK(guest->CreatePlayer("Guest", "", Bytes(16, 2), 2000, guestPlayer) == Result::Ok, "guest creates a player");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    std::string s = seenText();
    CHECK(s.find("check:zle:") != std::string::npos && s.find("check:tajne:") != std::string::npos &&
              s.find("added:Guest:") != std::string::npos,
          "host saw the checks and the guest's player with its owner (%s)", s.c_str());
    guest->LeaveRoom();
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(seenText().find("left:") != std::string::npos, "host told when the guest's machine leaves");

    // The host leaves: nobody can check passwords any more.
    hostStop = true;
    hostThread.join();
    host->LeaveRoom();
    auto third = NewClient();
    CHECK(third->Connect(2000, error) == Result::Ok, "third client connects");
    guest->JoinRoom(room.instance, "tajne", 2000); // guest back in, so the room stays
    third->WaitForRooms(2000);
    // (the guest re-joining fails: the host is gone; the room is empty and closed)
    CHECK(third->Rooms().empty() || (third->Rooms()[0].flags & proto::kSessionJoinDisabled),
          "after the checking host left: room gone or closed to new players");

    stop = true;
    serverThread.join();
    printf("%s\n", g_failures ? "FAILED" : "PASSED");
    return g_failures ? 1 : 0;
}
