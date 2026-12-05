// The LAN protocol of OpenCMR2 ("Internet / LAN (UDP)", src/net/net_session.cpp
// in OpenCMR2), as the bridge speaks it. Written for this project from the
// protocol description; the same in the official OpenCMR2 and in the version
// with a lobby, github.com/prbartosh/cmr2 (protocol 1).
//
// Search, raw UDP datagrams on the session port:
//   query  "CMR2" 1 version nonce:u32 application:guid
//   reply  "CMR2" 2 version nonce:u32 desc passwordRequired:u8
// Session, over ENet (opcode first; control on channel 0):
//   JOIN      version instance:guid password            client -> host
//   RESUME    version instance:guid machine:u8          client -> new host
//   ACCEPT    desc hostMachine:u8 self:u8 machines players
//   REJECT    result:u32
//   MACHINES  count:u8 (id:u8 address:u32 port:u16)*
//   PLAYER_ADD player / PLAYER_REMOVE id:u32 / PLAYER_DATA id:u32 data
//   SESSION_DESC desc
//   DATA      origin:u8 from:u32 to:u32 payload         channel 0 (guaranteed) or 1
// Strings and blobs: u32 length + bytes. Player ids are machine << 16 | n.
#pragma once

#include "wire.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace lan {

using cmr2::Bytes;
using cmr2::Guid;
using cmr2::Reader;
using cmr2::Writer;

const uint8_t kMagic[4] = {'C', 'M', 'R', '2'};
constexpr uint8_t kProtocol = 1;
constexpr uint8_t kQuery = 1, kReply = 2;

enum Op : uint8_t {
    OP_JOIN = 1,
    OP_RESUME,
    OP_ACCEPT,
    OP_REJECT,
    OP_MACHINES,
    OP_PLAYER_ADD,
    OP_PLAYER_REMOVE,
    OP_PLAYER_DATA,
    OP_SESSION_DESC,
    OP_DATA,
};

constexpr size_t kMaxText = 255;
constexpr size_t kMaxPlayerName = 63;
constexpr size_t kMaxPlayerData = 64 * 1024;
constexpr size_t kMaxMachines = 16;
constexpr size_t kMaxPlayers = 64;

// DirectPlay result codes the game understands (port/net.h).
constexpr uint32_t Err(uint32_t code)
{
    return 0x88770000u | code;
}
constexpr uint32_t kErrAccessDenied = Err(10);
constexpr uint32_t kErrNoConnection = Err(200);
constexpr uint32_t kErrNoNewPlayers = Err(230);
constexpr uint32_t kErrInvalidPassword = Err(360);

struct Desc {
    uint32_t flags = 0;
    Guid instance, application;
    uint32_t maxPlayers = 0, currentPlayers = 0, reserved1 = 0, reserved2 = 0;
    uint32_t user[4] = {};
    std::string name, password;
};

struct Player {
    uint32_t id = 0;
    uint8_t machine = 0;
    std::string shortName, longName;
    Bytes data;
};

struct Machine {
    uint8_t id = 0;
    uint32_t address = 0; // network byte order
    uint16_t port = 0;
};

inline void PutStr(Writer &w, const std::string &s)
{
    w.Blob(s.data(), s.size());
}

inline std::string GetStr(Reader &r, size_t max)
{
    Bytes b = r.Blob(max);
    std::string s(b.begin(), b.end());
    size_t nul = s.find('\0');
    if (nul != std::string::npos)
        s.resize(nul);
    return s;
}

inline void PutDesc(Writer &w, const Desc &d, bool withPassword)
{
    w.U32(d.flags);
    w.Id(d.instance);
    w.Id(d.application);
    w.U32(d.maxPlayers);
    w.U32(d.currentPlayers);
    w.U32(d.reserved1);
    w.U32(d.reserved2);
    for (uint32_t u : d.user)
        w.U32(u);
    PutStr(w, d.name.substr(0, kMaxText));
    PutStr(w, withPassword ? d.password.substr(0, kMaxText) : std::string());
}

inline bool GetDesc(Reader &r, Desc &d)
{
    d.flags = r.U32();
    d.instance = r.Id();
    d.application = r.Id();
    d.maxPlayers = r.U32();
    d.currentPlayers = r.U32();
    d.reserved1 = r.U32();
    d.reserved2 = r.U32();
    for (uint32_t &u : d.user)
        u = r.U32();
    d.name = GetStr(r, kMaxText);
    d.password = GetStr(r, kMaxText);
    return r.Ok();
}

inline void PutPlayer(Writer &w, const Player &p)
{
    w.U32(p.id);
    w.U8(p.machine);
    PutStr(w, p.shortName.substr(0, kMaxPlayerName));
    PutStr(w, p.longName.substr(0, kMaxPlayerName));
    w.Blob(p.data);
}

inline bool GetPlayer(Reader &r, Player &p)
{
    p.id = r.U32();
    p.machine = r.U8();
    p.shortName = GetStr(r, kMaxPlayerName);
    p.longName = GetStr(r, kMaxPlayerName);
    p.data = r.Blob(kMaxPlayerData);
    return r.Ok() && p.id != 0 && p.machine != 0 && (p.id >> 16) == p.machine;
}

inline void PutMachines(Writer &w, const std::vector<Machine> &machines)
{
    w.U8(uint8_t(machines.size()));
    for (const Machine &m : machines) {
        w.U8(m.id);
        w.U32(m.address);
        w.U16(m.port);
    }
}

inline bool GetMachines(Reader &r, std::vector<Machine> &machines)
{
    uint8_t n = r.U8();
    if (n > kMaxMachines)
        return false;
    machines.clear();
    for (int i = 0; i < n; ++i) {
        Machine m;
        m.id = r.U8();
        m.address = r.U32();
        m.port = r.U16();
        machines.push_back(m);
    }
    return r.Ok();
}

inline Writer Raw(uint8_t kind)
{
    Writer w;
    w.Raw(kMagic, 4);
    w.U8(kind);
    w.U8(kProtocol);
    return w;
}

} // namespace lan
