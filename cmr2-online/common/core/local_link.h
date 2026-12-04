// In-process server (M1): a ServerCore shared by every LocalLink of a
// LocalHub. Lets the DirectPlay imitation run without any network, and lets
// tests put several clients in one process.
#pragma once

#include "link.h"
#include "server_core.h"

#include <deque>
#include <map>
#include <mutex>

namespace cmr2 {

class LocalHub {
public:
    explicit LocalHub(ServerCore::LogFn log = nullptr, ServerConfig config = ServerConfig());

    // The hub used by the game DLL (one per process).
    static LocalHub &Process();

    std::unique_ptr<Link> NewLink();
    void SetLog(ServerCore::LogFn log);
    void AddDemoRoom(const std::string &name, const std::string &password, const Guid &application);

private:
    friend class LocalLink;
    uint32_t Attach();
    void Detach(uint32_t id);
    void Deliver(uint32_t from, proto::Channel channel, Bytes &&data);
    bool Take(uint32_t id, Packet &out);

    std::mutex m_lock;
    ServerCore m_core;
    std::map<uint32_t, std::deque<Packet>> m_inboxes;
    uint32_t m_nextId = 1;
};

} // namespace cmr2
