#include "server_runner.h"
#include "enet_server.h"

#include <chrono>
#include <condition_variable>

namespace cmr2 {

namespace {
std::condition_variable g_started;
}

bool ServerRunner::Start(const ServerSettings &settings, LogFn log, std::string &error)
{
    if (Running())
        return true;
    m_settings = settings;
    m_log = std::move(log);
    m_stop = false;
    m_startDone = false;
    m_thread = std::thread([this] { Run(); });
    std::unique_lock<std::mutex> lock(m_startMutex);
    g_started.wait(lock, [this] { return m_startDone; });
    if (!m_startOk) {
        error = m_startError;
        lock.unlock();
        m_thread.join();
        return false;
    }
    return true;
}

void ServerRunner::Stop()
{
    if (!m_thread.joinable())
        return;
    m_stop = true;
    m_thread.join();
}

ServerState ServerRunner::Snapshot()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_state;
}

void ServerRunner::Run()
{
    EnetServer server(m_settings.config, m_log);
    std::string error;
    bool ok = server.Start(m_settings.bind, m_settings.port, error);
    {
        std::lock_guard<std::mutex> lock(m_startMutex);
        m_startOk = ok;
        m_startError = error;
        m_startDone = true;
    }
    g_started.notify_all();
    if (!ok)
        return;

    using clock = std::chrono::steady_clock;
    auto lastSnapshot = clock::now() - std::chrono::seconds(1);
    auto lastStatus = clock::now();
    while (!m_stop) {
        server.Service(5);
        auto now = clock::now();
        if (now - lastSnapshot >= std::chrono::milliseconds(500)) {
            lastSnapshot = now;
            ServerState state;
            server.Describe(state);
            std::lock_guard<std::mutex> lock(m_mutex);
            m_state = std::move(state);
        }
        if (now - lastStatus >= std::chrono::minutes(5)) {
            lastStatus = now;
            if (m_log)
                m_log("status: " + std::to_string(server.Core().ClientCount()) + " clients, " +
                      std::to_string(server.Core().RoomCount()) + " rooms");
        }
    }
    if (m_log)
        m_log("stopping");
    server.Stop();
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_state = ServerState();
    }
    if (m_log)
        m_log("stopped");
}

} // namespace cmr2
