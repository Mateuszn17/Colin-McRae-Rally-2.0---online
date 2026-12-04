// Server room logic and client sessions through the in-process link, with
// the flow recorded from the real game in M0 (docs/M0-wyniki.md).
#include "client_session.h"
#include "local_link.h"

#include <cstdio>
#include <string>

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

static Guid App()
{
    Guid g;
    g.b[0] = 0x87; // any non-null GUID
    g.b[15] = 0xE0;
    return g;
}

// Waits until the session has an event (the local link delivers at once, so a few polls are enough).
static bool NextEvent(ClientSession &s, Event &out)
{
    for (int i = 0; i < 100; ++i) {
        s.Poll();
        if (s.HasEvents()) {
            out = s.FrontEvent();
            s.PopEvent();
            return true;
        }
    }
    return false;
}

static void DrainEvents(ClientSession &s)
{
    s.Poll();
    while (s.HasEvents())
        s.PopEvent();
}

int main()
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    LocalHub hub([](const std::string &line) { printf("     server: %s\n", line.c_str()); });

    ClientSession host(hub.NewLink(), proto::ClientKind::Test, App());
    ClientSession guest(hub.NewLink(), proto::ClientKind::Test, App());
    ClientSession third(hub.NewLink(), proto::ClientKind::Test, App());
    std::string error;
    CHECK(host.Connect(1000, error) == Result::Ok, "host connects (%s)", error.c_str());
    CHECK(guest.Connect(1000, error) == Result::Ok, "guest connects (%s)", error.c_str());
    CHECK(third.Connect(1000, error) == Result::Ok, "third client connects (%s)", error.c_str());

    // Host: Open(CREATE) with JOINDISABLED, as the game does.
    proto::SessionDesc desc;
    desc.flags = 0x2064;
    desc.application = App();
    desc.maxPlayers = 8;
    desc.user[0] = 8;
    CHECK(host.CreateRoom(desc, 1000) == Result::Ok, "host creates a room");
    CHECK(host.IsHost() && !host.Session().instance.IsNull(), "host is host, room has an instance GUID");
    uint32_t hostPlayer = 0;
    CHECK(host.CreatePlayer("Host", "Host", Bytes(16, 0xAA), 1000, hostPlayer) == Result::Ok && hostPlayer,
          "host creates its player (0x%08X)", hostPlayer);

    CHECK(guest.WaitForRooms(1000) == Result::Ok && guest.Rooms().size() == 1, "guest sees 1 room");
    Guid instance = guest.Rooms().empty() ? Guid() : guest.Rooms()[0].instance;
    CHECK(guest.JoinRoom(instance, "", 1000) == Result::Rejected &&
              guest.LastReject() == proto::Reason::JoinDisabled,
          "join refused while JOINDISABLED");

    // Host finishes its settings: name, max 6, password, joins enabled (0x2044).
    desc = host.Session();
    desc.name = "Gra";
    desc.maxPlayers = 6;
    desc.password = "tajne";
    desc.flags = 0x2044;
    CHECK(host.SetSessionDesc(desc), "host sets the session description");
    CHECK(host.Session().flags == 0x2044 && host.Session().name == "Gra", "host's copy updated at once");
    Event e;
    CHECK(NextEvent(host, e) && e.type == Event::SessionDesc && e.desc.name == "Gra", "SETSESSIONDESC echoed to host");

    CHECK(guest.WaitForRooms(1000) == Result::Ok && guest.Rooms().size() == 1, "guest lists rooms again");
    const proto::SessionDesc listed = guest.Rooms()[0];
    CHECK(listed.name == "Gra" && listed.password.empty() && (listed.flags & proto::kSessionPasswordRequired) &&
              listed.currentPlayers == 1 && listed.maxPlayers == 6,
          "room list: name, no password, PASSWORDREQUIRED flag, 1/6 players (\"%s\" pw=%zu flags=%X %u/%u)",
          listed.name.c_str(), listed.password.size(), listed.flags, listed.currentPlayers, listed.maxPlayers);

    CHECK(guest.JoinRoom(instance, "zle", 1000) == Result::Rejected &&
              guest.LastReject() == proto::Reason::WrongPassword,
          "wrong password refused");
    CHECK(guest.JoinRoom(instance, "tajne", 1000) == Result::Ok && guest.InRoom() && !guest.IsHost(),
          "right password accepted");
    CHECK(guest.Players().size() == 1 && guest.Players()[0].id == hostPlayer && guest.Players()[0].data.size() == 16,
          "guest knows the host's player (with its data) without a system message (%zu players, data %zu)",
          guest.Players().size(), guest.Players().empty() ? 0 : guest.Players()[0].data.size());
    CHECK(!guest.HasEvents(), "no CREATEPLAYER for players already in the room");
    CHECK(guest.Session().password == "tajne", "guest's session copy has the password");

    uint32_t guestPlayer = 0;
    CHECK(guest.CreatePlayer("Gosc", "Gosc", Bytes{1, 2, 3}, 1000, guestPlayer) == Result::Ok, "guest creates a player");
    CHECK(NextEvent(host, e) && e.type == Event::PlayerAdded && e.player.id == guestPlayer &&
              e.player.shortName == "Gosc" && e.player.data == Bytes({1, 2, 3}) && e.currentPlayers == 2,
          "host gets CREATEPLAYER for the guest (name, data, 2 players)");

    CHECK(guest.SetPlayerData(guestPlayer, Bytes{9, 9}), "guest sets player data");
    CHECK(NextEvent(host, e) && e.type == Event::PlayerData && e.from == guestPlayer && e.data == Bytes({9, 9}),
          "host gets SETPLAYERORGROUPDATA");
    CHECK(NextEvent(guest, e) && e.type == Event::PlayerData && e.from == guestPlayer,
          "SETPLAYERORGROUPDATA echoed to the guest");

    // Game data: to all players, guaranteed or not.
    uint8_t settings[452] = {3};
    settings[4] = 8; // game mode (network modes 8..12; the message filter checks it)
    host.SendData(hostPlayer, 0, true, settings, sizeof(settings));
    CHECK(NextEvent(guest, e) && e.type == Event::Data && e.from == hostPlayer && e.data.size() == 452 &&
              e.guaranteed,
          "guest receives the host's 452-byte guaranteed message");
    uint8_t car[32] = {0x0B};
    guest.SendData(guestPlayer, 0, false, car, sizeof(car));
    CHECK(NextEvent(host, e) && e.type == Event::Data && e.data.size() == 32 && !e.guaranteed && e.data[0] == 0x0B,
          "host receives the guest's unreliable car state");
    host.Poll();
    CHECK(!host.HasEvents(), "the sender does not get its own game message back");
    guest.SendData(hostPlayer, 0, true, car, sizeof(car)); // speaking for someone else's player
    host.Poll();
    CHECK(!host.HasEvents(), "messages on behalf of another machine's player are dropped");

    // Third client: room full when max = 2.
    desc = host.Session();
    desc.maxPlayers = 2;
    host.SetSessionDesc(desc);
    DrainEvents(host);
    CHECK(third.JoinRoom(instance, "tajne", 1000) == Result::Rejected && third.LastReject() == proto::Reason::RoomFull,
          "join refused when the room is full");
    desc.maxPlayers = 6;
    host.SetSessionDesc(desc);
    DrainEvents(host);
    DrainEvents(guest);
    CHECK(!guest.SetSessionDesc(desc), "the guest cannot change the session description");

    // Host leaves: guest gets DESTROYPLAYER, then HOST (order seen in M0).
    host.DestroyPlayer(hostPlayer);
    host.LeaveRoom();
    CHECK(NextEvent(guest, e) && e.type == Event::PlayerRemoved && e.player.id == hostPlayer &&
              e.player.shortName == "Host" && e.currentPlayers == 1,
          "guest gets DESTROYPLAYER for the host");
    CHECK(NextEvent(guest, e) && e.type == Event::Host, "then HOST: the guest is the new host");
    CHECK(guest.IsHost(), "guest is host now");
    desc = guest.Session();
    desc.name = "Nowa";
    CHECK(guest.SetSessionDesc(desc), "the new host can change the session description");
    CHECK(NextEvent(guest, e) && e.type == Event::SessionDesc && e.desc.name == "Nowa" && e.desc.password == "tajne",
          "the password survives host migration");

    CHECK(third.JoinRoom(instance, "tajne", 1000) == Result::Ok, "third client joins the migrated room");
    CHECK(third.Players().size() == 1 && third.Players()[0].id == guestPlayer, "third sees the remaining player");

    // Last machines leave: the room disappears.
    guest.LeaveRoom();
    third.LeaveRoom();
    CHECK(host.WaitForRooms(1000) == Result::Ok && host.Rooms().empty(), "empty room is removed");

    // Demo room for single-instance tests.
    hub.AddDemoRoom("Demo", "demo", App());
    CHECK(host.WaitForRooms(1000) == Result::Ok && host.Rooms().size() == 1 &&
              (host.Rooms()[0].flags & proto::kSessionPasswordRequired),
          "demo room listed with a password");
    CHECK(host.JoinRoom(host.Rooms()[0].instance, "demo", 1000) == Result::Ok && host.Players().size() == 1,
          "demo room can be joined");
    host.LeaveRoom();
    CHECK(host.WaitForRooms(1000) == Result::Ok && host.Rooms().size() == 1, "demo room stays after leaving");

    // Protocol version check.
    {
        Writer w;
        w.U8(uint8_t(proto::Op::Hello));
        w.U32(proto::kMagic);
        w.U16(proto::kVersion + 1);
        auto link = hub.NewLink();
        std::string err;
        link->Connect(err);
        link->Send(proto::kReliable, std::move(w.Out()));
        Packet p;
        bool rejected = link->Poll(p) && p.data.size() >= 2 && p.data[0] == uint8_t(proto::Op::Rejected);
        CHECK(rejected, "a client with another protocol version is rejected");
    }

    printf("%s\n", g_failures ? "FAILED" : "PASSED");
    return g_failures ? 1 : 0;
}
