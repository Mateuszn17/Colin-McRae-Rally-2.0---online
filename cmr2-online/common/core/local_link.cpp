#include "local_link.h"

namespace cmr2 {

class LocalLink final : public Link {
public:
    explicit LocalLink(LocalHub &hub) : m_hub(hub) {}
    ~LocalLink() override { Close(); }

    bool Connect(std::string &error) override
    {
        if (m_id)
            return true;
        m_id = m_hub.Attach();
        if (!m_id) {
            error = "the built-in server refused the connection";
            m_lost = true;
            return false;
        }
        return true;
    }
    bool Connected() const override { return m_id != 0; }
    bool Lost() const override { return m_lost; }
    void Send(proto::Channel channel, Bytes &&data) override
    {
        if (m_id)
            m_hub.Deliver(m_id, channel, std::move(data));
    }
    bool Poll(Packet &out) override { return m_id && m_hub.Take(m_id, out); }
    void Close() override
    {
        if (m_id) {
            m_hub.Detach(m_id);
            m_id = 0;
        }
    }
    std::string Describe() const override { return "built-in test server"; }

private:
    LocalHub &m_hub;
    uint32_t m_id = 0;
    bool m_lost = false;
};

LocalHub::LocalHub(ServerCore::LogFn log, ServerConfig config)
    : m_core(
          [this](ServerCore::ClientId to, proto::Channel channel, Bytes &&data) {
              // Called with m_lock held (from Deliver / Attach / Detach).
              auto it = m_inboxes.find(to);
              if (it != m_inboxes.end())
                  it->second.push_back(Packet{channel, std::move(data)});
          },
          std::move(log), config)
{
}

LocalHub &LocalHub::Process()
{
    static LocalHub *hub = new LocalHub(); // never destroyed: may be used during DLL unload
    return *hub;
}

std::unique_ptr<Link> LocalHub::NewLink()
{
    return std::unique_ptr<Link>(new LocalLink(*this));
}

void LocalHub::SetLog(ServerCore::LogFn log)
{
    std::lock_guard<std::mutex> lock(m_lock);
    m_core.SetLog(std::move(log));
}

void LocalHub::AddDemoRoom(const std::string &name, const std::string &password, const Guid &application)
{
    std::lock_guard<std::mutex> lock(m_lock);
    m_core.AddDemoRoom(name, password, application);
}

uint32_t LocalHub::Attach()
{
    std::lock_guard<std::mutex> lock(m_lock);
    uint32_t id = m_nextId++;
    m_inboxes[id];
    if (!m_core.OnConnect(id)) {
        m_inboxes.erase(id);
        return 0;
    }
    return id;
}

void LocalHub::Detach(uint32_t id)
{
    std::lock_guard<std::mutex> lock(m_lock);
    m_core.OnDisconnect(id);
    m_inboxes.erase(id);
}

void LocalHub::Deliver(uint32_t from, proto::Channel channel, Bytes &&data)
{
    std::lock_guard<std::mutex> lock(m_lock);
    m_core.OnPacket(from, channel, data.data(), data.size());
}

bool LocalHub::Take(uint32_t id, Packet &out)
{
    std::lock_guard<std::mutex> lock(m_lock);
    auto it = m_inboxes.find(id);
    if (it == m_inboxes.end() || it->second.empty())
        return false;
    out = std::move(it->second.front());
    it->second.pop_front();
    return true;
}

} // namespace cmr2
