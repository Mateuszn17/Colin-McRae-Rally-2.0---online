// M0 logging probes: wrap the real DirectPlay objects and log every call.
#pragma once

#include "dplay_iface.h"

// Private interface answered only by the probe wrappers (lets tests check that
// the object handed out by CoCreateInstance is the wrapper).
// {6E1C2F3A-9B57-4C1E-8D2A-3C4F5B6A7D80}
static const GUID IID_Cmr2NetProbe = {0x6E1C2F3A, 0x9B57, 0x4C1E, {0x8D, 0x2A, 0x3C, 0x4F, 0x5B, 0x6A, 0x7D, 0x80}};

IUnknown *Probe_WrapDirectPlay(IDirectPlay4A_ *real);
IUnknown *Probe_WrapLobby(IDirectPlayLobby3A_ *real);
