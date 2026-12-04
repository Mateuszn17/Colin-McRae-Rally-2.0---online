#include "cmr2net.h"
#include "log.h"
#include "lang.h"

#include <cstdlib>

namespace {

Cmr2NetConfig g_config;

std::string IniPath()
{
    char exe[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::string path(exe);
    size_t slash = path.find_last_of("\\/");
    path = slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
    return path + "cmr2net.ini";
}

std::string ReadString(const std::string &ini, const char *section, const char *key, const std::string &def)
{
    char buffer[256] = {};
    GetPrivateProfileStringA(section, key, def.c_str(), buffer, sizeof(buffer), ini.c_str());
    std::string s(buffer);
    // Allow "; comment" after the value.
    size_t semicolon = s.find(';');
    if (semicolon != std::string::npos)
        s = s.substr(0, semicolon);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
        s.pop_back();
    return s;
}

int ReadInt(const std::string &ini, const char *section, const char *key, int def)
{
    std::string s = ReadString(ini, section, key, std::to_string(def));
    return s.empty() ? def : atoi(s.c_str());
}

} // namespace

const Cmr2NetConfig &Config()
{
    return g_config;
}

void Config_Load()
{
    std::string ini = IniPath();
    bool exists = GetFileAttributesA(ini.c_str()) != INVALID_FILE_ATTRIBUTES;
    Cmr2NetConfig c;
    c.serverAddress = ReadString(ini, "server", "address", c.serverAddress);
    c.askAddress = ReadInt(ini, "server", "ask_address", 1) != 0;
    c.connectionName = ReadString(ini, "game", "connection_name", c.connectionName);
    c.showOriginalConnections = ReadInt(ini, "game", "show_original_connections", 1) != 0;
    c.demoRoom = ReadInt(ini, "test", "demo_room", 0) != 0;
    c.demoRoomName = ReadString(ini, "test", "demo_room_name", c.demoRoomName);
    c.demoRoomPassword = ReadString(ini, "test", "demo_room_password", c.demoRoomPassword);
    c.logLevel = ReadInt(ini, "log", "level", 1);
    c.directConnections = ReadInt(ini, "net", "direct", 1) != 0;
    int timeout = ReadInt(ini, "server", "timeout_ms", int(c.timeoutMs));
    c.timeoutMs = timeout < 500 ? 500u : unsigned(timeout);
    if (c.connectionName.empty())
        c.connectionName = Cmr2NetConfig().connectionName;
    std::string language = ReadString(ini, "game", "language", "");
    cmr2::SetLang(cmr2::LangFromCode(language));
    g_config = c;
    Log_Write("config: %s%s", ini.c_str(), exists ? "" : " (not found, defaults)");
    Log_Write("config: server=%s, ask_address=%d, connection_name=\"%s\", show_original_connections=%d, demo_room=%d, log level=%d",
              c.serverAddress.c_str(), c.askAddress ? 1 : 0, c.connectionName.c_str(), c.showOriginalConnections ? 1 : 0, c.demoRoom ? 1 : 0,
              c.logLevel);
    Log_Write("config: direct connections=%d", c.directConnections ? 1 : 0);
    Log_Write("config: language=%s -> %s", language.empty() ? "(Windows)" : language.c_str(),
              cmr2::LangCode(cmr2::CurrentLang()));
}

void Config_SaveServerAddress(const std::string &address)
{
    g_config.serverAddress = address;
    if (!WritePrivateProfileStringA("server", "address", address.c_str(), IniPath().c_str()))
        Log_Write("config: cannot save the server address (%lu)", GetLastError());
}
