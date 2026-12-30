#ifndef SOCKET_H
#define SOCKET_H

#ifdef WINSOCK
#include "socket_windows.h"
#else
#include "socket_linux.h"
#endif

#include "../network.h"

// P2P phase 7: socket/coopnet transports deleted. This header now only
// carries the platform socket API used by the P2P transport.
// (gGetHostName is declared in network.h since phase 6.)
SOCKET socket_initialize(void);
void socket_shutdown(SOCKET socket);

#endif
