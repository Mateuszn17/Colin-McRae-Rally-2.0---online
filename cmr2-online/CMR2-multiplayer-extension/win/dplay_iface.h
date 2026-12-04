// IDirectPlay4A and IDirectPlayLobby3A as C++ abstract classes.
//
// MSVC lays out the virtual table of a single-inheritance class in declaration
// order, so these match the COM vtables the game calls through raw offsets
// (e.g. Open at 0x60, Send at 0x68, EnumConnections at 0x8c in CMR2Decomp).
// The order below must never change.
#pragma once

#include "dplay_types.h"
#include <unknwn.h>

struct IDirectPlay4A_ : public IUnknown {
    // IDirectPlay2
    virtual HRESULT STDMETHODCALLTYPE AddPlayerToGroup(DPID group, DPID player) = 0;              // 0x0c
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;                                                // 0x10
    virtual HRESULT STDMETHODCALLTYPE CreateGroup(LPDPID group, LPDPNAME name, LPVOID data, DWORD size,
                                                  DWORD flags) = 0;                               // 0x14
    virtual HRESULT STDMETHODCALLTYPE CreatePlayer(LPDPID player, LPDPNAME name, HANDLE event, LPVOID data,
                                                   DWORD size, DWORD flags) = 0;                  // 0x18
    virtual HRESULT STDMETHODCALLTYPE DeletePlayerFromGroup(DPID group, DPID player) = 0;         // 0x1c
    virtual HRESULT STDMETHODCALLTYPE DestroyGroup(DPID group) = 0;                               // 0x20
    virtual HRESULT STDMETHODCALLTYPE DestroyPlayer(DPID player) = 0;                             // 0x24
    virtual HRESULT STDMETHODCALLTYPE EnumGroupPlayers(DPID group, LPGUID instance, LPDPENUMPLAYERSCALLBACK2 cb,
                                                       LPVOID ctx, DWORD flags) = 0;              // 0x28
    virtual HRESULT STDMETHODCALLTYPE EnumGroups(LPGUID instance, LPDPENUMPLAYERSCALLBACK2 cb, LPVOID ctx,
                                                 DWORD flags) = 0;                                // 0x2c
    virtual HRESULT STDMETHODCALLTYPE EnumPlayers(LPGUID instance, LPDPENUMPLAYERSCALLBACK2 cb, LPVOID ctx,
                                                  DWORD flags) = 0;                               // 0x30
    virtual HRESULT STDMETHODCALLTYPE EnumSessions(LPDPSESSIONDESC2 desc, DWORD timeout,
                                                   LPDPENUMSESSIONSCALLBACK2 cb, LPVOID ctx, DWORD flags) = 0; // 0x34
    virtual HRESULT STDMETHODCALLTYPE GetCaps(LPVOID caps, DWORD flags) = 0;                      // 0x38
    virtual HRESULT STDMETHODCALLTYPE GetGroupData(DPID group, LPVOID data, LPDWORD size, DWORD flags) = 0; // 0x3c
    virtual HRESULT STDMETHODCALLTYPE GetGroupName(DPID group, LPVOID data, LPDWORD size) = 0;    // 0x40
    virtual HRESULT STDMETHODCALLTYPE GetMessageCount(DPID player, LPDWORD count) = 0;            // 0x44
    virtual HRESULT STDMETHODCALLTYPE GetPlayerAddress(DPID player, LPVOID data, LPDWORD size) = 0; // 0x48
    virtual HRESULT STDMETHODCALLTYPE GetPlayerCaps(DPID player, LPVOID caps, DWORD flags) = 0;   // 0x4c
    virtual HRESULT STDMETHODCALLTYPE GetPlayerData(DPID player, LPVOID data, LPDWORD size, DWORD flags) = 0; // 0x50
    virtual HRESULT STDMETHODCALLTYPE GetPlayerName(DPID player, LPVOID data, LPDWORD size) = 0;  // 0x54
    virtual HRESULT STDMETHODCALLTYPE GetSessionDesc(LPVOID data, LPDWORD size) = 0;              // 0x58
    virtual HRESULT STDMETHODCALLTYPE Initialize(LPGUID guid) = 0;                                // 0x5c
    virtual HRESULT STDMETHODCALLTYPE Open(LPDPSESSIONDESC2 desc, DWORD flags) = 0;               // 0x60
    virtual HRESULT STDMETHODCALLTYPE Receive(LPDPID from, LPDPID to, DWORD flags, LPVOID data,
                                              LPDWORD size) = 0;                                  // 0x64
    virtual HRESULT STDMETHODCALLTYPE Send(DPID from, DPID to, DWORD flags, LPVOID data, DWORD size) = 0; // 0x68
    virtual HRESULT STDMETHODCALLTYPE SetGroupData(DPID group, LPVOID data, DWORD size, DWORD flags) = 0; // 0x6c
    virtual HRESULT STDMETHODCALLTYPE SetGroupName(DPID group, LPDPNAME name, DWORD flags) = 0;   // 0x70
    virtual HRESULT STDMETHODCALLTYPE SetPlayerData(DPID player, LPVOID data, DWORD size, DWORD flags) = 0; // 0x74
    virtual HRESULT STDMETHODCALLTYPE SetPlayerName(DPID player, LPDPNAME name, DWORD flags) = 0; // 0x78
    virtual HRESULT STDMETHODCALLTYPE SetSessionDesc(LPDPSESSIONDESC2 desc, DWORD flags) = 0;     // 0x7c
    // IDirectPlay3
    virtual HRESULT STDMETHODCALLTYPE AddGroupToGroup(DPID parent, DPID group) = 0;               // 0x80
    virtual HRESULT STDMETHODCALLTYPE CreateGroupInGroup(DPID parent, LPDPID group, LPDPNAME name, LPVOID data,
                                                         DWORD size, DWORD flags) = 0;            // 0x84
    virtual HRESULT STDMETHODCALLTYPE DeleteGroupFromGroup(DPID parent, DPID group) = 0;          // 0x88
    virtual HRESULT STDMETHODCALLTYPE EnumConnections(const GUID *application, LPDPENUMCONNECTIONSCALLBACK cb,
                                                      LPVOID ctx, DWORD flags) = 0;               // 0x8c
    virtual HRESULT STDMETHODCALLTYPE EnumGroupsInGroup(DPID group, LPGUID instance, LPDPENUMPLAYERSCALLBACK2 cb,
                                                        LPVOID ctx, DWORD flags) = 0;             // 0x90
    virtual HRESULT STDMETHODCALLTYPE GetGroupConnectionSettings(DWORD flags, DPID group, LPVOID data,
                                                                 LPDWORD size) = 0;               // 0x94
    virtual HRESULT STDMETHODCALLTYPE InitializeConnection(LPVOID connection, DWORD flags) = 0;   // 0x98
    virtual HRESULT STDMETHODCALLTYPE SecureOpen(LPCDPSESSIONDESC2 desc, DWORD flags, LPVOID security,
                                                 LPVOID credentials) = 0;                         // 0x9c
    virtual HRESULT STDMETHODCALLTYPE SendChatMessage(DPID from, DPID to, DWORD flags, LPVOID chat) = 0; // 0xa0
    virtual HRESULT STDMETHODCALLTYPE SetGroupConnectionSettings(DWORD flags, DPID group, LPVOID connection) = 0; // 0xa4
    virtual HRESULT STDMETHODCALLTYPE StartSession(DWORD flags, DPID group) = 0;                  // 0xa8
    virtual HRESULT STDMETHODCALLTYPE GetGroupFlags(DPID group, LPDWORD flags) = 0;               // 0xac
    virtual HRESULT STDMETHODCALLTYPE GetGroupParent(DPID group, LPDPID parent) = 0;              // 0xb0
    virtual HRESULT STDMETHODCALLTYPE GetPlayerAccount(DPID player, DWORD flags, LPVOID data, LPDWORD size) = 0; // 0xb4
    virtual HRESULT STDMETHODCALLTYPE GetPlayerFlags(DPID player, LPDWORD flags) = 0;             // 0xb8
    // IDirectPlay4
    virtual HRESULT STDMETHODCALLTYPE GetGroupOwner(DPID group, LPDPID owner) = 0;                // 0xbc
    virtual HRESULT STDMETHODCALLTYPE SetGroupOwner(DPID group, DPID owner) = 0;                  // 0xc0
    virtual HRESULT STDMETHODCALLTYPE SendEx(DPID from, DPID to, DWORD flags, LPVOID data, DWORD size,
                                             DWORD priority, DWORD timeout, LPVOID context, LPDWORD msgId) = 0; // 0xc4
    virtual HRESULT STDMETHODCALLTYPE GetMessageQueue(DPID from, DPID to, DWORD flags, LPDWORD count,
                                                      LPDWORD bytes) = 0;                         // 0xc8
    virtual HRESULT STDMETHODCALLTYPE CancelMessage(DWORD msgId, DWORD flags) = 0;                // 0xcc
    virtual HRESULT STDMETHODCALLTYPE CancelPriority(DWORD minPriority, DWORD maxPriority, DWORD flags) = 0; // 0xd0
};

struct IDirectPlayLobby3A_ : public IUnknown {
    // IDirectPlayLobby
    virtual HRESULT STDMETHODCALLTYPE Connect(DWORD flags, LPVOID *directPlay, IUnknown *outer) = 0;     // 0x0c
    virtual HRESULT STDMETHODCALLTYPE CreateAddress(REFGUID sp, REFGUID dataType, LPCVOID data, DWORD dataSize,
                                                    LPVOID address, LPDWORD addressSize) = 0;    // 0x10
    virtual HRESULT STDMETHODCALLTYPE EnumAddress(LPVOID cb, LPCVOID address, DWORD size, LPVOID ctx) = 0; // 0x14
    virtual HRESULT STDMETHODCALLTYPE EnumAddressTypes(LPVOID cb, REFGUID sp, LPVOID ctx, DWORD flags) = 0; // 0x18
    virtual HRESULT STDMETHODCALLTYPE EnumLocalApplications(LPVOID cb, LPVOID ctx, DWORD flags) = 0;     // 0x1c
    virtual HRESULT STDMETHODCALLTYPE GetConnectionSettings(DWORD appId, LPVOID data, LPDWORD size) = 0; // 0x20
    virtual HRESULT STDMETHODCALLTYPE ReceiveLobbyMessage(DWORD flags, DWORD appId, LPDWORD messageFlags,
                                                          LPVOID data, LPDWORD size) = 0;        // 0x24
    virtual HRESULT STDMETHODCALLTYPE RunApplication(DWORD flags, LPDWORD appId, LPVOID connection,
                                                     HANDLE event) = 0;                          // 0x28
    virtual HRESULT STDMETHODCALLTYPE SendLobbyMessage(DWORD flags, DWORD appId, LPVOID data, DWORD size) = 0; // 0x2c
    virtual HRESULT STDMETHODCALLTYPE SetConnectionSettings(DWORD flags, DWORD appId, LPVOID connection) = 0; // 0x30
    virtual HRESULT STDMETHODCALLTYPE SetLobbyMessageEvent(DWORD flags, DWORD appId, HANDLE event) = 0;   // 0x34
    // IDirectPlayLobby2
    virtual HRESULT STDMETHODCALLTYPE CreateCompoundAddress(LPVOID elements, DWORD count, LPVOID address,
                                                            LPDWORD size) = 0;                   // 0x38
    // IDirectPlayLobby3
    virtual HRESULT STDMETHODCALLTYPE ConnectEx(DWORD flags, REFIID riid, LPVOID *directPlay, IUnknown *outer) = 0; // 0x3c
    virtual HRESULT STDMETHODCALLTYPE RegisterApplication(DWORD flags, LPVOID desc) = 0;          // 0x40
    virtual HRESULT STDMETHODCALLTYPE UnregisterApplication(DWORD flags, REFGUID application) = 0; // 0x44
    virtual HRESULT STDMETHODCALLTYPE WaitForConnectionSettings(DWORD flags) = 0;                 // 0x48
};
