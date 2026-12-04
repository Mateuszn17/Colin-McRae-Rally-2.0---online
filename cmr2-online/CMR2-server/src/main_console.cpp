// cmr2-server-console: the CMR2 Online server without a window (headless
// machines; Linux later, M7). Same settings file and log as cmr2-server.exe.
//
// One process, one UDP port, many rooms. Settings in cmr2-server.ini next to
// the exe (created with defaults on first start), overridable on the command
// line. Logs to the console and to cmr2-server.log next to the exe.
#include "enet_link.h"
#include "enet_server.h"
#include "server_settings.h"

#include <atomic>
#include <csignal>
#include <cstdio>
#include <ctime>
#include <string>

namespace {

std::atomic<bool> g_stop{false};
cmr2::LogFile *g_logFile = nullptr;

void OnSignal(int)
{
    g_stop = true;
}

void Log(const std::string &text)
{
    std::string line = cmr2::NowText() + "  " + text;
    printf("%s\n", line.c_str());
    fflush(stdout);
    if (g_logFile)
        g_logFile->Write(line);
}

void Usage()
{
    printf("cmr2-server-console %s - CMR2 Online server without a window\n\n"
           "  cmr2-server-console [--port N] [--bind ADDRESS] [--config FILE]\n\n"
           "Settings: cmr2-server.ini next to the exe (created on first start).\n",
           cmr2::kServerVersion);
}

} // namespace

int main(int argc, char **argv)
{
    std::string dir = cmr2::ExeDir();
    std::string iniPath = dir + "cmr2-server.ini";
    std::string portArg, bindArg;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if ((a == "--port" || a == "-p") && i + 1 < argc)
            portArg = argv[++i];
        else if (a == "--bind" && i + 1 < argc)
            bindArg = argv[++i];
        else if (a == "--config" && i + 1 < argc)
            iniPath = argv[++i];
        else {
            Usage();
            return a == "--help" || a == "-h" || a == "/?" ? 0 : 2;
        }
    }

    cmr2::LogFile logFile(dir + "cmr2-server.log");
    g_logFile = &logFile;
    cmr2::ServerSettings s = cmr2::LoadServerSettings(iniPath, portArg, bindArg);
    Log(std::string("cmr2-server-console ") + cmr2::kServerVersion + ", protocol " +
        std::to_string(cmr2::proto::kVersion));
    Log("settings: " + s.iniPath + (s.iniCreated ? " (created with defaults)" : ""));

    cmr2::EnetServer server(s.config, Log);
    std::string error;
    if (!server.Start(s.bind, s.port, error)) {
        Log("ERROR: " + error);
        return 1;
    }
    std::string port = std::to_string(s.port);
    Log("listening on UDP port " + port + (s.bind.empty() ? "" : ", address " + s.bind) + "; up to " +
        std::to_string(s.config.maxClients) + " clients, " + std::to_string(s.config.maxRooms) + " rooms; direct connections between players " +
        (s.config.directConnections ? "on" : "off"));
    for (const std::string &ip : cmr2::LocalAddresses())
        Log("  this computer: " + ip + "  -> players type: " + ip +
            (s.port == cmr2::kDefaultServerPort ? "" : ":" + port));
    Log("from the internet: open UDP port " + port + " on the router and give players its public address");
    Log("press Ctrl+C to stop");

    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);
    std::time_t lastStatus = std::time(nullptr);
    while (!g_stop) {
        server.Service(10);
        std::time_t now = std::time(nullptr);
        if (now - lastStatus >= 300) {
            lastStatus = now;
            Log("status: " + std::to_string(server.Core().ClientCount()) + " clients, " +
                std::to_string(server.Core().RoomCount()) + " rooms");
        }
    }
    Log("stopping");
    server.Stop();
    Log("stopped");
    g_logFile = nullptr;
    return 0;
}
