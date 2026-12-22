/* <winsock2.h> on macOS and other POSIX hosts: BSD sockets under the Winsock names the game's netplay uses. */
#pragma once
#include <windows.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>

typedef int SOCKET;
#define INVALID_SOCKET (-1)
#define SOCKET_ERROR   (-1)
typedef struct { WORD wVersion, wHighVersion; char szDescription[1]; char szSystemStatus[1]; } WSADATA;
#ifndef MAKEWORD
#define MAKEWORD(a, b) ((WORD)(((BYTE)(a)) | ((WORD)((BYTE)(b))) << 8))
#endif
static inline int WSAStartup(WORD v, WSADATA *d) { (void)v; if (d) memset(d, 0, sizeof *d); return 0; }
static inline int WSACleanup(void) { return 0; }
static inline int WSAGetLastError(void) { return errno; }
static inline int closesocket(SOCKET s) { return close(s); }
static inline int ioctlsocket(SOCKET s, long cmd, unsigned long *arg)
{
    if (cmd == (long)FIONBIO) {
        int fl = fcntl(s, F_GETFL, 0);
        return fcntl(s, F_SETFL, *arg ? fl | O_NONBLOCK : fl & ~O_NONBLOCK);
    }
    { int v = (int)*arg; int r = ioctl(s, (unsigned long)cmd, &v); *arg = (unsigned long)v; return r; }
}
#define WSAEWOULDBLOCK EWOULDBLOCK
#define WSAECONNRESET  ECONNRESET
#define WSAEMSGSIZE    EMSGSIZE
#define WSAEINPROGRESS EINPROGRESS
#define WSAEALREADY    EALREADY
#define WSAEISCONN     EISCONN
#define SD_SEND    SHUT_WR
#define SD_RECEIVE SHUT_RD
#define SD_BOTH    SHUT_RDWR
typedef struct sockaddr SOCKADDR;
typedef struct sockaddr_in SOCKADDR_IN;
