// Client side of the protocol, in DirectPlay terms but without DirectPlay
// structures (portable: used by the game DLL and later by OpenCMR2).
//
// Requests that DirectPlay answers synchronously (Open, CreatePlayer) wait for
// the server's answer by polling the link. Everything that arrives
// unsolicited becomes an Event, in arrival order.
#pragma once

#include "link.h"

#include <deque>
#include <memory>
#include <vector>

namespace cmr2 {

enum class Result {
    Ok,
    Timeout,
    ConnectionLost,
    Rejected, // see LastReject()
};

struct Event {
    enum Type { PlayerAdded, PlayerRemoved, PlayerData, SessionDesc, Host, Data, SessionLost, JoinCheck, MemberLeft };
    Type type = Data;
    proto::Player player;        // PlayerAdded / PlayerRemoved
    uint32_t currentPlayers = 0; // PlayerAdded / PlayerRemoved
    proto::SessionDesc desc;     // SessionDesc
    uint32_t from = 0, to = 0;   // Data; PlayerData: from = player
    Bytes data;                  // Data / PlayerData
    bool guaranteed = true;      // Data
    uint32_t owner = 0;          // PlayerAdded / PlayerRemoved: client id of the owning machine (0 = unknown)
                                 // JoinCheck / MemberLeft: the client
    uint32_t token = 0;          // JoinCheck: answer with AnswerJoin(token, ...)
    std::string password;        // JoinCheck
};

class ClientSession {
public:
    ClientSession(std::unique_ptr<Link> link, proto::ClientKind kind, const Guid &application);
    ~ClientSession();

    // Connects and exchanges Hello/Welcome.
    Result Connect(uint32_t timeoutMs, std::string &error);
    bool Connected() const { return m_welcomed && !m_lost; }
    const Link &GetLink() const { return *m_link; }

    // Processes everything received so far.
    void Poll();

    // Room list: RequestRooms asks, Rooms() is the last answer.
    void RequestRooms();
    bool RoomsReceived() const { return m_roomsReceived; }
    const std::vector<proto::SessionDesc> &Rooms() const { return m_rooms; }
    Result WaitForRooms(uint32_t timeoutMs);

    // hostChecks: the server asks this client (JoinCheck events) whether a
    // joining machine may come in, instead of comparing a password itself.
    Result CreateRoom(const proto::SessionDesc &desc, uint32_t timeoutMs, bool hostChecks = false);
    void AnswerJoin(uint32_t token, bool accepted);
    Result JoinRoom(const Guid &instance, const std::string &password, uint32_t timeoutMs);
    void LeaveRoom();
    bool InRoom() const { return m_inRoom; }
    bool IsHost() const { return m_isHost; }
    const proto::SessionDesc &Session() const { return m_session; }
    // Everybody in the room, local players included, in creation order.
    const std::vector<proto::Player> &Players() const { return m_players; }
    const proto::Player *FindPlayer(uint32_t id) const;
    bool IsLocalPlayer(uint32_t id) const;
    uint32_t FirstLocalPlayer() const { return m_localPlayers.empty() ? 0 : m_localPlayers.front(); }

    Result CreatePlayer(const std::string &shortName, const std::string &longName, const Bytes &data,
                        uint32_t timeoutMs, uint32_t &id);
    bool DestroyPlayer(uint32_t id);
    bool SetPlayerData(uint32_t id, const Bytes &data);
    // Host only; updates the local copy at once (as DirectPlay does).
    bool SetSessionDesc(const proto::SessionDesc &desc);
    void SendData(uint32_t from, uint32_t to, bool guaranteed, const uint8_t *data, size_t size);

    bool HasEvents() const { return !m_events.empty(); }
    size_t EventCount() const { return m_events.size(); }
    Event &FrontEvent() { return m_events.front(); }
    void PopEvent() { m_events.pop_front(); }

    proto::Op LastRejectedOp() const { return m_rejectOp; }
    proto::Reason LastReject() const { return m_reject; }

private:
    void Handle(const Packet &packet);
    template <typename Done> Result WaitFor(uint32_t timeoutMs, Done done);
    void Send(proto::Channel channel, Writer &w);
    void ResetRoom();

    std::unique_ptr<Link> m_link;
    proto::ClientKind m_kind;
    Guid m_application;
    bool m_welcomed = false;
    bool m_lost = false;

    std::vector<proto::SessionDesc> m_rooms;
    bool m_roomsReceived = false;

    bool m_inRoom = false;
    bool m_isHost = false;
    proto::SessionDesc m_session;
    std::vector<proto::Player> m_players;
    std::vector<uint32_t> m_localPlayers;
    std::deque<Event> m_events;

    // Pending synchronous request.
    proto::Op m_waitOp = proto::Op(0);
    bool m_answered = false;
    uint32_t m_playerTag = 0;
    uint32_t m_createdPlayer = 0;
    proto::Op m_rejectOp = proto::Op(0);
    proto::Reason m_reject = proto::Reason::None;
};

} // namespace cmr2
