// cmr2online-bridge: runs in the background next to OpenCMR2 (on macOS a
// LaunchAgent set up by the installer) and connects it to a CMR2 Online server.
//
//   cmr2online-bridge [--config FILE] [--server HOST[:PORT]] [--port N]
//                     [--game-port N] [--log FILE] [--verbose]
//
// Settings (cmr2online-bridge.ini next to the program, or --config):
//   [server] address = serwer.example.com:28700
//   [bridge] port = 28710        ; the game's [net] peers points here
//            game_port = 28620   ; the game's [net] port
//            verbose = 1         ; also log the game's connections and the traffic
//            direct = 0          ; everything through the server (default 1: car states
//                                ; straight to the other players when the routers allow it)
// Ctrl+C / SIGTERM stops it.
#include "bridge.h"
#include "enet_link.h"

#include <atomic>
#include <climits>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <map>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <unistd.h>
#endif

namespace {

const char *kVersion = "1.0";
std::atomic<bool> g_stop{false};
FILE *g_logFile = nullptr;

void OnSignal(int)
{
    g_stop = true;
}

std::string NowText()
{
    std::time_t t = std::time(nullptr);
    std::tm tm = {};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char b[32];
    std::strftime(b, sizeof(b), "%Y-%m-%d %H:%M:%S", &tm);
    return b;
}

void Log(const std::string &text)
{
    std::string line = NowText() + "  " + text;
    printf("%s\n", line.c_str());
    fflush(stdout);
    if (g_logFile) {
        fprintf(g_logFile, "%s\n", line.c_str());
        fflush(g_logFile);
    }
}

std::string ExeDir()
{
    char path[4096] = {};
#ifdef _WIN32
    GetModuleFileNameA(nullptr, path, sizeof(path));
#elif defined(__APPLE__)
    uint32_t size = sizeof(path);
    if (_NSGetExecutablePath(path, &size) != 0)
        return "./";
#else
    ssize_t n = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (n <= 0)
        return "./";
#endif
    std::string s(path);
    size_t slash = s.find_last_of("\\/");
    return slash == std::string::npos ? std::string("./") : s.substr(0, slash + 1);
}

std::map<std::string, std::string> ReadIni(const std::string &path)
{
    std::map<std::string, std::string> values;
    std::ifstream in(path);
    std::string line, section;
    auto trim = [](std::string s) {
        size_t a = s.find_first_not_of(" \t\r\n");
        size_t b = s.find_last_not_of(" \t\r\n");
        return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
    };
    while (std::getline(in, line)) {
        size_t comment = line.find_first_of(";#");
        if (comment != std::string::npos)
            line = line.substr(0, comment);
        line = trim(line);
        if (line.empty())
            continue;
        if (line.front() == '[' && line.back() == ']') {
            section = trim(line.substr(1, line.size() - 2));
            continue;
        }
        size_t eq = line.find('=');
        if (eq != std::string::npos)
            values[section + "." + trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
    }
    return values;
}

uint16_t Port(const std::string &s, uint16_t fallback)
{
    long v = s.empty() ? 0 : std::strtol(s.c_str(), nullptr, 10);
    return v > 0 && v < 65536 ? uint16_t(v) : fallback;
}

} // namespace

int main(int argc, char **argv)
{
    std::string config = ExeDir() + "cmr2online-bridge.ini";
    std::string server, port, gamePort, logPath;
    bool verbose = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (a == "--config")
            config = next();
        else if (a == "--server")
            server = next();
        else if (a == "--port")
            port = next();
        else if (a == "--game-port")
            gamePort = next();
        else if (a == "--verbose")
            verbose = true;
        else if (a == "--log")
            logPath = next();
        else {
            printf("cmr2online-bridge %s - connects OpenCMR2 to a CMR2 Online server\n\n"
                   "  cmr2online-bridge [--config FILE] [--server HOST[:PORT]] [--port N] [--game-port N] [--log FILE]\n",
                   kVersion);
            return a == "--help" || a == "-h" ? 0 : 2;
        }
    }
    auto ini = ReadIni(config);
    bridge::Config c;
    c.server = server.empty() ? ini["server.address"] : server;
    c.port = Port(port.empty() ? ini["bridge.port"] : port, 28710);
    c.gamePort = Port(gamePort.empty() ? ini["bridge.game_port"] : gamePort, 28620);
    c.verbose = verbose || ini["bridge.verbose"] == "1";
    c.direct = ini["bridge.direct"] != "0";
    c.log = Log;
    if (logPath.empty())
        logPath = ExeDir() + "cmr2online-bridge.log";
    // Appended, so the log of a run that crashed survives the restart (launchd KeepAlive);
    // over 1 MB it moves to <log>.1 at start.
    if (FILE *old = fopen(logPath.c_str(), "rb")) {
        fseek(old, 0, SEEK_END);
        long size = ftell(old);
        fclose(old);
        if (size > 1024 * 1024) {
            std::string previous = logPath + ".1";
            std::remove(previous.c_str());
            std::rename(logPath.c_str(), previous.c_str());
        }
    }
    g_logFile = fopen(logPath.c_str(), "a");

    Log(std::string("cmr2online-bridge ") + kVersion + ", settings: " + config);
    bridge::Bridge b(c);
    std::string error;
    if (!b.Start(error)) {
        Log("ERROR: " + error);
        return 1;
    }
    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);
    while (!g_stop)
        b.Step(10);
    Log("stopping");
    b.Stop();
    if (g_logFile)
        fclose(g_logFile);
    return 0;
}
