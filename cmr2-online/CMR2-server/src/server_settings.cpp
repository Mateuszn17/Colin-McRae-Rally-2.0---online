#include "server_settings.h"
#include "enet_link.h"

#include <climits>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <set>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#endif

namespace cmr2 {

const char *const kServerVersion = "1.0";

namespace {

const char *kDefaultIni = R"(; CMR2 Online - ustawienia serwera (cmr2-server.exe)
; Po zmianie uruchom serwer ponownie.

[server]
; Port UDP, ktory trzeba otworzyc w zaporze i przekierowac na routerze
port=28700
; Adres karty sieciowej, na ktorej sluchac (puste = wszystkie)
bind=
; Najwiecej polaczonych gier (komputerow) naraz
max_clients=64
; Najwiecej pokojow (gier) naraz
max_rooms=32
; 1 = gracze w pokoju lacza sie tez bezposrednio: stany aut ida prosto miedzy nimi
;     (mniejsze opoznienie), gdy ich routery na to pozwalaja; reszta przez serwer.
;     Gracze w pokoju widza wtedy nawzajem swoje adresy IP. 0 = wszystko przez serwer
direct=1

[ui]
; Jezyk okna / window language: pl, en; puste = jezyk Windows / empty = Windows language
language=
)";

// Minimal ini reader: [section] and key=value, ';' or '#' comments.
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
        if (eq == std::string::npos)
            continue;
        values[section + "." + trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
    }
    return values;
}

long ToNumber(const std::string &s, long fallback, long min, long max)
{
    if (s.empty() || s.find_first_not_of("0123456789") != std::string::npos)
        return fallback;
    long v = std::strtol(s.c_str(), nullptr, 10);
    return v < min || v > max ? fallback : v;
}

} // namespace

std::string ExeDir()
{
#ifdef _WIN32
    char path[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, path, MAX_PATH);
#else
    char path[PATH_MAX] = {};
    ssize_t n = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (n <= 0)
        return "./";
#endif
    std::string s(path);
    size_t slash = s.find_last_of("\\/");
    return slash == std::string::npos ? std::string("./") : s.substr(0, slash + 1);
}

ServerSettings LoadServerSettings(const std::string &iniPath, const std::string &portArg, const std::string &bindArg)
{
    ServerSettings s;
    s.iniPath = iniPath;
    {
        std::ifstream probe(iniPath);
        if (!probe.good()) {
            std::ofstream out(iniPath);
            out << kDefaultIni;
            s.iniCreated = out.good();
        }
    }
    auto ini = ReadIni(iniPath);
    s.port = uint16_t(ToNumber(portArg.empty() ? ini["server.port"] : portArg, kDefaultServerPort, 1, 65535));
    s.bind = bindArg.empty() ? ini["server.bind"] : bindArg;
    s.config.maxClients = uint32_t(ToNumber(ini["server.max_clients"], 64, 2, 4000));
    s.config.maxRooms = uint32_t(ToNumber(ini["server.max_rooms"], 32, 1, 1000));
    s.config.directConnections = ini["server.direct"] != "0";
    s.language = ini["ui.language"];
    return s;
}

bool SaveIniValue(const std::string &iniPath, const std::string &section, const std::string &key,
                  const std::string &value)
{
    std::vector<std::string> lines;
    {
        std::ifstream in(iniPath);
        std::string line;
        while (std::getline(in, line))
            lines.push_back(line);
    }
    const char *blank = " \t\r";
    std::string current;
    bool done = false;
    size_t insertAt = std::string::npos; // end of the section, if the key is missing
    for (size_t i = 0; i < lines.size() && !done; ++i) {
        std::string t = lines[i];
        size_t a = t.find_first_not_of(blank);
        t = a == std::string::npos ? std::string() : t.substr(a);
        if (!t.empty() && t[0] == '[') {
            size_t close = t.find(']');
            current = close == std::string::npos ? t.substr(1) : t.substr(1, close - 1);
            if (current == section)
                insertAt = i + 1;
            continue;
        }
        if (current != section)
            continue;
        if (!t.empty() && t[0] != ';' && t[0] != '#')
            insertAt = i + 1;
        if (t.compare(0, key.size(), key) != 0)
            continue;
        size_t eq = t.find_first_not_of(blank, key.size());
        if (eq != std::string::npos && t[eq] == '=') {
            lines[i] = key + "=" + value;
            done = true;
        }
    }
    if (!done) {
        if (insertAt == std::string::npos) {
            lines.push_back("");
            lines.push_back("[" + section + "]");
            insertAt = lines.size();
        }
        lines.insert(lines.begin() + std::ptrdiff_t(insertAt), key + "=" + value);
    }
    std::ofstream out(iniPath, std::ios::trunc);
    for (const std::string &line : lines)
        out << line << '\n';
    return out.good();
}

bool SaveServerPort(const std::string &iniPath, uint16_t port)
{
    return SaveIniValue(iniPath, "server", "port", std::to_string(port));
}

std::vector<std::string> LocalAddresses()
{
    std::set<std::string> found;
    EnsureEnet(); // WSAStartup on Windows
    char name[256] = {};
    if (gethostname(name, sizeof(name)) == 0) {
        addrinfo hints = {};
        hints.ai_family = AF_INET;
        addrinfo *list = nullptr;
        if (getaddrinfo(name, nullptr, &hints, &list) == 0) {
            for (addrinfo *a = list; a; a = a->ai_next) {
                char ip[INET_ADDRSTRLEN] = {};
                auto sin = reinterpret_cast<sockaddr_in *>(a->ai_addr);
                if (inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof(ip)) && std::strncmp(ip, "127.", 4) != 0)
                    found.insert(ip);
            }
            freeaddrinfo(list);
        }
    }
    return std::vector<std::string>(found.begin(), found.end());
}

LogFile::LogFile(const std::string &path, long maxBytes) : m_path(path), m_maxBytes(maxBytes)
{
    Open();
}

LogFile::~LogFile()
{
    if (m_file)
        fclose(m_file);
}

void LogFile::Open()
{
    m_file = fopen(m_path.c_str(), "a");
}

void LogFile::Write(const std::string &line)
{
    if (!m_file)
        return;
    fprintf(m_file, "%s\n", line.c_str());
    fflush(m_file);
    if (ftell(m_file) >= m_maxBytes) {
        fclose(m_file);
        std::string old = m_path + ".1";
        std::remove(old.c_str());
        std::rename(m_path.c_str(), old.c_str());
        Open();
    }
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

} // namespace cmr2
