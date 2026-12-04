// Thread-safe text log written next to the game exe (one file per run).
#pragma once

#include <string>
#include "dplay_types.h"

// File name: <prefix>_<date>_<time>_<pid>.log; banner is the first line.
void Log_Init(HMODULE self, const char *prefix, const char *banner);
void Log_Shutdown();
void Log_Write(const char *fmt, ...);

// Rate limiter for calls the game repeats every frame: true for the first
// `first` occurrences of `key`, then for every `every`-th one.
bool Log_Allow(const char *key, unsigned first = 20, unsigned every = 500);

std::string Fmt_Guid(const GUID *guid);
std::string Fmt_Hr(HRESULT hr);
std::string Fmt_Name(LPCDPNAME name);
std::string Fmt_Session(LPCDPSESSIONDESC2 desc);
std::string Fmt_Hex(const void *data, DWORD size, DWORD max = 48);
const char *Fmt_SysType(DWORD type);

// Message statistics, written by Stats_Dump at the end of the log.
// key: first DWORD of the payload (or the size when shorter).
void Stats_Record(char direction, bool system, DWORD key, DWORD size, DWORD flags);
void Stats_Dump();
