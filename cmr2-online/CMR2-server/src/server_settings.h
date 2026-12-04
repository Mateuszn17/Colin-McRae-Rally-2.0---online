// Settings and helpers shared by both server front-ends: the window
// (cmr2-server.exe) and the console (cmr2-server-console.exe, later Linux).
#pragma once

#include "server_core.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace cmr2 {

extern const char *const kServerVersion;

struct ServerSettings {
    std::string iniPath;
    bool iniCreated = false; // written with defaults on this start
    uint16_t port = 0;
    std::string bind; // empty = all interfaces
    ServerConfig config;
    std::string language; // window language: "pl", "en", empty = Windows language
};

// Folder of the running exe, with a trailing separator.
std::string ExeDir();

// Reads (creating it with defaults when missing) the ini; portArg / bindArg
// from the command line override it when not empty.
ServerSettings LoadServerSettings(const std::string &iniPath, const std::string &portArg = std::string(),
                                  const std::string &bindArg = std::string());

// Writes key=value in [section], keeping the rest of the file (comments too).
bool SaveIniValue(const std::string &iniPath, const std::string &section, const std::string &key,
                  const std::string &value);
// port= in [server] (the window's port field).
bool SaveServerPort(const std::string &iniPath, uint16_t port);

// IPv4 addresses of this computer (without 127.x), to tell players what to type.
std::vector<std::string> LocalAddresses();

// "2026-12-02 21:06:54"
std::string NowText();

// cmr2-server.log with a size limit: at maxBytes it becomes cmr2-server.log.1
// (replacing the older one) and a new file starts, so floods cannot fill the disk.
class LogFile {
public:
    explicit LogFile(const std::string &path, long maxBytes = 20L * 1024 * 1024);
    ~LogFile();
    void Write(const std::string &line);

private:
    void Open();
    std::string m_path;
    long m_maxBytes;
    FILE *m_file = nullptr;
};

} // namespace cmr2
