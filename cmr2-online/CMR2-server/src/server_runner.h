// The server in its own thread, for the window: the network loop never waits
// for the user interface, and the window reads a copy of the state.
#pragma once

#include "server_core.h"
#include "server_settings.h"

#include <atomic>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace cmr2 {

class ServerRunner {
public:
    using LogFn = std::function<void(const std::string &line)>; // called on the server thread

    ~ServerRunner() { Stop(); }

    // Opens the port and starts the thread; false + error when the port is taken.
    bool Start(const ServerSettings &settings, LogFn log, std::string &error);
    void Stop();
    bool Running() const { return m_thread.joinable(); }

    // The state as of at most ~0.5 s ago.
    ServerState Snapshot();

private:
    void Run();

    ServerSettings m_settings;
    LogFn m_log;
    std::thread m_thread;
    std::atomic<bool> m_stop{false};
    std::mutex m_mutex;
    ServerState m_state;
    // Start handshake: the thread opens the port and reports the result.
    std::mutex m_startMutex;
    bool m_startDone = false;
    bool m_startOk = false;
    std::string m_startError;
};

} // namespace cmr2
