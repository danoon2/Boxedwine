/*
 *  Copyright (C) 2012-2025  The BoxedWine Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.
 */

#include "boxedwine.h"

#include "knativesocket.h"
#include "ksocket.h"
#include "kstat.h"
#include "bufferaccess.h"

#include <memory>
#include <new>

#ifdef __EMSCRIPTEN__
extern "C" {
extern unsigned int bw_net_get_room_ipv4();
}
#endif

#ifdef WIN32
#undef BOOL
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
static int winsock_intialized;
#define BOOL unsigned int
#pragma comment(lib, "Ws2_32.lib")
#undef min
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <net/if.h>
#include <netdb.h>
#ifdef __MACH__
#include <ifaddrs.h>
#include <net/if_dl.h>
#endif

void closesocket(int socket) { close(socket); }

#if !defined(TCP_KEEPIDLE) && defined(TCP_KEEPALIVE)
#define TCP_KEEPIDLE TCP_KEEPALIVE
#endif

#endif

#define K_SIOCGIFHWADDR 0x8927
#define K_SIOCGIFCONF 0x8912
#define K_SIOCGIFADDR 0x8915
#define K_SIOCGIFFLAGS 0x8913
#define K_SIOCGIFBRDADDR 0x8919
#define K_SIOCGIFNETMASK 0x891b
#define K_SIOCGIFMTU 0x8921
#define K_SIOCGIFINDEX 0x8933
#define K_SIOCGIWNAME 0x8b01

#define K_IFF_UP 0x1
#define K_IFF_BROADCAST 0x2
#define K_IFF_LOOPBACK 0x8
#define K_IFF_RUNNING 0x40
#define K_IFF_MULTICAST 0x1000

#define K_ARPHRD_ETHER 1
#define K_ARPHRD_LOOPBACK 772

std::vector<std::shared_ptr<KNativeSocketObject>> waitingNativeSockets;
fd_set waitingReadset;
fd_set waitingWriteset;
fd_set waitingErrorset;
int maxSocketId;

struct KNetworkInterfaceStats {
    U64 rxBytes = 0;
    U64 rxPackets = 0;
    U64 txBytes = 0;
    U64 txPackets = 0;
};

static BOXEDWINE_MUTEX networkStatsMutex;
static KNetworkInterfaceStats eth0Stats;

BString socketAddressName(KMemory* memory, U32 address, U32 len);
U32 ipAddress();
#ifdef _DEBUG
#define LOG_SOCK if (0) klog_fmt
#else
#define LOG_SOCK if (0) klog_fmt
#endif

#ifdef BOXEDWINE_MULTI_THREADED
#include "knativethread.h"
static KNativeThread* checkWaitingNativeSocketsThread;
static BOXEDWINE_MUTEX checkWaitingNativeSocketsThreadMutex;
static BOXEDWINE_MUTEX waitingNodeMutex;
static bool checkWaitingNativeSocketsThreadDone;
static S32 nativeSocketPipe[2];
#endif

static void recordEth0Rx(U32 bytes) {
    if (!bytes) {
        return;
    }
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(networkStatsMutex);
    eth0Stats.rxBytes += bytes;
    eth0Stats.rxPackets++;
}

static void recordEth0Tx(U32 bytes) {
    if (!bytes) {
        return;
    }
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(networkStatsMutex);
    eth0Stats.txBytes += bytes;
    eth0Stats.txPackets++;
}

static void appendProcNetDevLine(BString& result, const char* name, const KNetworkInterfaceStats& stats) {
    char buffer[512];
    snprintf(buffer, sizeof(buffer), "%6s:%8llu %7llu    0    0    0     0          0         0 %8llu %7llu    0    0    0     0       0          0\n",
        name,
        (unsigned long long)stats.rxBytes,
        (unsigned long long)stats.rxPackets,
        (unsigned long long)stats.txBytes,
        (unsigned long long)stats.txPackets);
    result += buffer;
}

#ifdef __MACH__
// A Mac's hostname may have no IPv4 record even when Wi-Fi or Ethernet is up.
static U32 macLanAddress() {
    struct ifaddrs* interfaces = nullptr;
    if (getifaddrs(&interfaces) != 0) {
        return 0;
    }
    U32 ip = 0;
    for (const struct ifaddrs* entry = interfaces; entry; entry = entry->ifa_next) {
        const unsigned int required = IFF_UP | IFF_RUNNING | IFF_BROADCAST;
        if (!entry->ifa_addr || entry->ifa_addr->sa_family != AF_INET ||
            (entry->ifa_flags & required) != required || (entry->ifa_flags & (IFF_LOOPBACK | IFF_POINTOPOINT))) {
            continue;
        }
        const auto* address = reinterpret_cast<const struct sockaddr_in*>(entry->ifa_addr);
        U32 candidate = address->sin_addr.s_addr;
        if (candidate && (ntohl(candidate) >> 16) != 0xa9fe) { // Skip self-assigned 169.254.x.x.
            ip = candidate;
            break;
        }
    }
    freeifaddrs(interfaces);
    return ip;
}
#endif

static U32 fallbackEth0IpAddress() {
#ifdef __MACH__
    if (U32 ip = macLanAddress()) {
        return ip;
    }
#endif
    return 0x0f02000a; // 10.0.2.15 in network byte order on x86.
}

static U32 eth0IpAddress() {
#ifdef __EMSCRIPTEN__
    U32 roomIp = bw_net_get_room_ipv4();
    if (roomIp) {
        return roomIp;
    }
#endif
    U32 ip = ipAddress();
    if (!ip || ip == 0x0100007f) {
        return fallbackEth0IpAddress();
    }
    return ip;
}

const std::vector<KEmulatedNetworkInterface>& getEmulatedNetworkInterfaces() {
    static std::vector<KEmulatedNetworkInterface> result;
    if (result.empty()) {
        KEmulatedNetworkInterface lo = {};
        lo.name = "lo";
        lo.index = 1;
        lo.ipv4 = 0x0100007f; // 127.0.0.1
        lo.netmask = 0x000000ff; // 255.0.0.0
        lo.broadcast = 0;
        lo.flags = K_IFF_UP | K_IFF_LOOPBACK | K_IFF_RUNNING;
        lo.mtu = 65536;
        lo.hardwareType = K_ARPHRD_LOOPBACK;
        lo.prefixLength = 8;
        result.push_back(lo);

        KEmulatedNetworkInterface eth0 = {};
        eth0.name = "eth0";
        eth0.index = 2;
        eth0.ipv4 = eth0IpAddress();
        eth0.netmask = 0x00ffffff; // 255.255.255.0
        eth0.broadcast = (eth0.ipv4 & eth0.netmask) | ~eth0.netmask;
        eth0.flags = K_IFF_UP | K_IFF_BROADCAST | K_IFF_RUNNING | K_IFF_MULTICAST;
        eth0.mtu = 1500;
        eth0.hardwareType = K_ARPHRD_ETHER;
        eth0.mac[0] = 0x02;
        eth0.mac[1] = 0x00;
        eth0.mac[2] = 0x5e;
        eth0.mac[3] = 0x10;
        eth0.mac[4] = 0x00;
        eth0.mac[5] = 0x02;
        eth0.prefixLength = 24;
        result.push_back(eth0);
    }
    if (result.size() > 1) {
        KEmulatedNetworkInterface& eth0 = result[1];
        eth0.ipv4 = eth0IpAddress();
        eth0.broadcast = (eth0.ipv4 & eth0.netmask) | ~eth0.netmask;
    }
    return result;
}

const KEmulatedNetworkInterface* getEmulatedNetworkInterfaceByName(const BString& name) {
    const std::vector<KEmulatedNetworkInterface>& interfaces = getEmulatedNetworkInterfaces();
    for (U32 i = 0; i < interfaces.size(); ++i) {
        if (name == interfaces[i].name) {
            return &interfaces[i];
        }
    }
    return nullptr;
}

const KEmulatedNetworkInterface* getEmulatedNetworkInterfaceByIndex(U32 index) {
    const std::vector<KEmulatedNetworkInterface>& interfaces = getEmulatedNetworkInterfaces();
    for (U32 i = 0; i < interfaces.size(); ++i) {
        if (interfaces[i].index == index) {
            return &interfaces[i];
        }
    }
    return nullptr;
}

void writeEmulatedNetworkSockAddr(KMemory* memory, U32 address, U32 ipv4) {
    memory->writew(address, K_AF_INET);
    memory->writew(address + 2, 0);
    memory->writed(address + 4, ipv4);
    memory->memset(address + 8, 0, 8);
}

static U32 nativeNetworkUnavailable(KNativeSocketObject* socket) {
    socket->error = K_ENETUNREACH;
    return -K_ENETUNREACH;
}

FsOpenNode* openProcNetDev(const std::shared_ptr<FsNode>& node, U32 flags, U32 data) {
    KNetworkInterfaceStats eth0Snapshot;
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(networkStatsMutex);
        eth0Snapshot = eth0Stats;
    }

    BString result = B("Inter-|   Receive                                                |  Transmit\n"
        " face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n");
    const std::vector<KEmulatedNetworkInterface>& interfaces = getEmulatedNetworkInterfaces();
    for (U32 i = 0; i < interfaces.size(); ++i) {
        appendProcNetDevLine(result, interfaces[i].name, interfaces[i].index == 2 ? eth0Snapshot : KNetworkInterfaceStats());
    }
    return new BufferAccess(node, flags, result);
}

void updateWaitingList() {
    FD_ZERO(&waitingReadset);
    FD_ZERO(&waitingWriteset);
    FD_ZERO(&waitingErrorset);
    
#ifdef BOXEDWINE_MULTI_THREADED
    maxSocketId = nativeSocketPipe[0];
    FD_SET(nativeSocketPipe[0], &waitingReadset);
#else
    maxSocketId = 0;
#endif
    for (auto& s : waitingNativeSockets) {
        bool errorSet = false;
        if (s->nativeSocket < 0) {
            continue;
        }
#ifndef BOXEDWINE_MSVC
        if (s->nativeSocket>=FD_SETSIZE) {
            kpanic_fmt("updateWaitingList %d socket is too large to select on", s->nativeSocket);
        }
#endif
        if (s->readingCond->parentsCount()) {
            FD_SET(s->nativeSocket, &waitingReadset);
            FD_SET(s->nativeSocket, &waitingErrorset);
            errorSet = true;
        }
        if (s->writingCond->parentsCount()) {
            FD_SET(s->nativeSocket, &waitingWriteset);
            if (!errorSet)
                FD_SET(s->nativeSocket, &waitingErrorset);
        }
        if (s->nativeSocket>maxSocketId)
            maxSocketId = s->nativeSocket;
    }
}

bool checkWaitingNativeSockets(int timeout) {
    struct timeval t;
    t.tv_sec = 0;
    t.tv_usec = timeout*1000;

#ifdef BOXEDWINE_MULTI_THREADED
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(waitingNodeMutex);
        updateWaitingList();
    }
    {
#else
    if (waitingNativeSockets.size()) {
        updateWaitingList();
        if (maxSocketId==0)
            return false;
#endif           
        int result = select(maxSocketId + 1, &waitingReadset, &waitingWriteset, &waitingErrorset, (timeout>=0?&t: nullptr));
        if (result) {
#ifdef BOXEDWINE_MULTI_THREADED
            if (FD_ISSET(nativeSocketPipe[0], &waitingReadset)) {
                char buf = 0;
                ::recv(nativeSocketPipe[0], &buf, 1, 0);
                return true;
            }
#endif
            BOXEDWINE_CONDITION* conditions[1024] = { };
            U32 conditionCount = 0;
            {
                BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(waitingNodeMutex);                

                for (auto& s : waitingNativeSockets) {
                    if ((FD_ISSET(s->nativeSocket, &waitingReadset) || FD_ISSET(s->nativeSocket, &waitingErrorset)) && s->readingCond->waitCount()) {
                        if (conditionCount<1024) conditions[conditionCount++]=&s->readingCond;
                    }
                    if ((FD_ISSET(s->nativeSocket, &waitingWriteset) || FD_ISSET(s->nativeSocket, &waitingErrorset)) && s->writingCond->waitCount()) {
                        if (conditionCount<1024) conditions[conditionCount++]=&s->writingCond;
                    }
                }
            }
            for (U32 i=0;i<conditionCount;i++) {
                BOXEDWINE_CONDITION& c = *conditions[i];
                BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(c);
                BOXEDWINE_CONDITION_SIGNAL_ALL(c);
            }
        }
        return true;
    }
    return false;
}

void setNativeBlocking(int nativeSocket, bool blocking) {
#ifdef WIN32
    u_long mode = blocking?0:1;
    ioctlsocket(nativeSocket, FIONBIO, &mode);           
#else
    if (blocking)
        fcntl(nativeSocket, F_SETFL, fcntl(nativeSocket, F_GETFL, 0) & ~O_NONBLOCK);
    else
        fcntl(nativeSocket, F_SETFL, fcntl(nativeSocket, F_GETFL, 0) | O_NONBLOCK);
#endif
}

#ifdef BOXEDWINE_MULTI_THREADED
static int checkWaitingNativeSockets_thread(void *ptr) {
    while(!checkWaitingNativeSocketsThreadDone) {
        checkWaitingNativeSockets(1000);
    }
    return 0;
}

void startNativeSocketsThread() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(checkWaitingNativeSocketsThreadMutex);
    if (!checkWaitingNativeSocketsThread) {
        Platform::nativeSocketPair(nativeSocketPipe);
        setNativeBlocking(nativeSocketPipe[0], false);
        setNativeBlocking(nativeSocketPipe[1], false);
        checkWaitingNativeSocketsThread = KNativeThread::createAndStartThread(checkWaitingNativeSockets_thread, B("NativeSockeThread"), (void *)nullptr);
    }    
}

void stopNativeSocketsThread() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(checkWaitingNativeSocketsThreadMutex);
    if (checkWaitingNativeSocketsThread) {
        checkWaitingNativeSocketsThreadDone = true;
        char buf = 0;
        ::send(nativeSocketPipe[1], &buf, 1, 0);
        checkWaitingNativeSocketsThread->wait();
        checkWaitingNativeSocketsThreadDone = false;
        checkWaitingNativeSocketsThread = nullptr;
    }
}
#endif

void addWaitingNativeSocket(const std::shared_ptr<KNativeSocketObject>& s) {
    if (s->nativeSocket < 0) {
        return;
    }
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(waitingNodeMutex);
    for (auto& waitingSocket : waitingNativeSockets) {
        if (waitingSocket->nativeSocket == s->nativeSocket) {
            return;
        }
    }

    waitingNativeSockets.push_back(s);
#ifdef BOXEDWINE_MULTI_THREADED
    startNativeSocketsThread();
    char buf = 2;
    ::send(nativeSocketPipe[1], &buf, 1, 0);
#endif
}

void removeWaitingSocket(S32 nativeSocket) {
    if (nativeSocket < 0) {
        return;
    }
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(waitingNodeMutex);
        for (int i = 0; i < (int)waitingNativeSockets.size(); i++) {
            if (waitingNativeSockets[i]->nativeSocket == nativeSocket) {
                waitingNativeSockets.erase(waitingNativeSockets.begin() + i);
                break;
            }
        }
    }
#ifdef BOXEDWINE_MULTI_THREADED
    char buf = 3;
    ::send(nativeSocketPipe[1], &buf, 1, 0);
#endif
}

S32 translateNativeSocketError(const std::shared_ptr<KNativeSocketObject>& s, int error) {
    S32 result = 0;
#ifdef WIN32
    if (error == WSAENOTCONN) {
        result = -K_ENOTCONN;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "ENOTCONN", result);
    }
    else if (error == WSAEWOULDBLOCK) {
        result = -K_EWOULDBLOCK;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "EWOULDBLOCK", result);
    }
    else if (error == WSAETIMEDOUT) {
        result = -K_ETIMEDOUT;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "ETIMEDOUT", result);
    }
    else if (error == WSAECONNRESET) {
        result = -K_ECONNRESET;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "ECONNRESET", result);
    }
    else if (error == WSAEDESTADDRREQ) {
        result = -K_EDESTADDRREQ;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "EDESTADDRREQ", result);
    }
    else if (error == WSAEHOSTUNREACH) {
        result = -K_EHOSTUNREACH;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "EHOSTUNREACH", result);
    }
    else if (error == WSAEADDRNOTAVAIL) {
        result = -K_EADDRNOTAVAIL;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "EADDRNOTAVAIL", result);
    }
    else if (error == WSAECONNREFUSED) {
        result = -K_ECONNREFUSED;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "ECONNREFUSED", result);
    }
    else if (error == WSAEISCONN) {
        result = -K_EISCONN;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "EISCONN", result);
    }
    else if (error == WSAEMSGSIZE) {
        result = -K_EMSGSIZE;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "EMSGSIZE", result);
    }
    else {
        result = -K_EIO;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "EIO", result);
    }

#else 
    if (error == ENOTCONN) {
        result = -K_ENOTCONN;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "ENOTCONN", error);
    }
    else if (error == EWOULDBLOCK) {
        result = -K_EWOULDBLOCK;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "EWOULDBLOCK", error);
    }
    else if (error == ETIMEDOUT) {
        result = -K_ETIMEDOUT;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "ETIMEDOUT", error);
    }
    else if (error == ECONNRESET) {
        result = -K_ECONNRESET;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "ECONNRESET", error);
    }
    else if (error == EDESTADDRREQ) {
        result = -K_EDESTADDRREQ;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "EDESTADDRREQ", error);
    }
    else if (error == EHOSTUNREACH) {
        result = -K_EHOSTUNREACH;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "EHOSTUNREACH", error);
    }
    else if (error == EADDRNOTAVAIL) {
        result = -K_EADDRNOTAVAIL;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "EADDRNOTAVAIL", error);
    }
    else if (error == EISCONN) {
        result = -K_EISCONN;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "EISCONN", error);
    }
    else if (error == ECONNREFUSED) {
        result = -K_ECONNREFUSED;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "ECONNREFUSED", error);
    } else if (error == EMSGSIZE) {
        result = -K_EMSGSIZE;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "EMSGSIZE", error);
    } else if (error == EAFNOSUPPORT) {
        result = -K_EAFNOSUPPORT;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "EAFNOSUPPORT", error);
    } else if (error == EINPROGRESS) {
        result = -K_EINPROGRESS;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "EINPROGRESS", error);
    } else if (error == EPERM) {
        result = -K_EPERM;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "EPERM", error);
    } else {
        result = -K_EIO;
        LOG_SOCK("  native socket: %x error %s(%x)", s->nativeSocket, "UKNOWN/EIO", error);
    }
#endif
    return result;
}

static S32 handleNativeSocketError(const std::shared_ptr<KNativeSocketObject>& s, bool write, int nativeError) {
    S32 result = translateNativeSocketError(s, nativeError);
    s->error = -result;
#ifndef BOXEDWINE_MULTI_THREADED
    if (result == -K_EWOULDBLOCK) {
        addWaitingNativeSocket(s);
        if (s->blocking) {
            if (write) {
                BOXEDWINE_CONDITION_LOCK(s->writingCond);
                BOXEDWINE_CONDITION_WAIT(s->writingCond);
                BOXEDWINE_CONDITION_UNLOCK(s->writingCond);
            } else {
                BOXEDWINE_CONDITION_LOCK(s->readingCond);
                BOXEDWINE_CONDITION_WAIT(s->readingCond);
                BOXEDWINE_CONDITION_UNLOCK(s->readingCond);
            }
        }
    }    
#endif
    return result;
}

S32 handleNativeSocketError(const std::shared_ptr<KNativeSocketObject>& s, bool write) {
#ifdef WIN32
    return handleNativeSocketError(s, write, WSAGetLastError());
#else
    return handleNativeSocketError(s, write, errno);
#endif
}

#ifndef __EMSCRIPTEN__
std::shared_ptr<KSocketObject> KSocketObject::createInetSocket(U32 domain, U32 type, U32 protocol) {
    return std::make_shared<KNativeSocketObject>(domain, type, protocol);
}
#endif

KNativeSocketObject::KNativeSocketObject(U32 domain, U32 type, U32 protocol) : KSocketObject(KTYPE_NATIVE_SOCKET, domain, type, protocol),
    connecting(false),
    readingCond(std::make_shared<BoxedWineCondition>(B("KNativeSocketObject::readingCond"))),
    writingCond(std::make_shared<BoxedWineCondition>(B("KNativeSocketObject::writingCond"))) {
#ifdef WIN32
    if (!winsock_intialized) {
        WSADATA wsaData;
        static_cast<void>(WSAStartup(0x0202, &wsaData));
        winsock_intialized=1;
    }
#endif
    U32 nativeType = 0;
    U32 nativeProtocol = 0;

    this->nativeSocket = -1;

    if (type == K_SOCK_STREAM) {
        nativeType = SOCK_STREAM;
    } else if (type == K_SOCK_DGRAM) {
        nativeType = SOCK_DGRAM;
    } else if (type == K_SOCK_RAW) {
        nativeType = SOCK_RAW;
    } else if (type == K_SOCK_RDM) {
        nativeType = SOCK_RDM;
    } else if (type == K_SOCK_SEQPACKET) {
        nativeType = SOCK_SEQPACKET;
    } else {
        this->error = K_EPROTOTYPE;
        return;
    }
    if (protocol == 0) {
        nativeProtocol = IPPROTO_IP ;
    } else if (protocol == 1) {
        nativeProtocol = IPPROTO_ICMP;
    } else if (protocol == 2) {
        nativeProtocol = IPPROTO_IGMP;
    } else if (protocol == 6) {
        nativeProtocol = IPPROTO_TCP;
    } else if (protocol == 12) {
        nativeProtocol = IPPROTO_PUP;
    } else if (protocol == 17) {
        nativeProtocol = IPPROTO_UDP;
    } else if (protocol == 22) {
        nativeProtocol = IPPROTO_IDP;
    } else if (protocol == 255) {
        nativeProtocol = IPPROTO_RAW;
    } else {
        this->error = -K_EPROTOTYPE;
        nativeProtocol = IPPROTO_IP;
    }
    if (this->error) {
        return;
    }
#ifdef __EMSCRIPTEN__
    this->error = 0;
    return;
#endif
    this->nativeSocket = (S32)socket(AF_INET, nativeType, nativeProtocol);
    LOG_SOCK("%x native socket: %x open nativeType=%x nativeProtocol=%x", KThread::currentThread()->id, nativeSocket, nativeType, nativeProtocol);
#ifndef BOXEDWINE_MULTI_THREADED
    setNativeBlocking(this->nativeSocket, false);
#endif
}

KNativeSocketObject::~KNativeSocketObject() {
    LOG_SOCK("native socket: %x close", nativeSocket);
    if (this->nativeSocket >= 0) {
        closesocket(this->nativeSocket);
    }
    removeWaitingSocket(this->nativeSocket);
    this->nativeSocket = -1;
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(this->readingCond);
        BOXEDWINE_CONDITION_SIGNAL_ALL(this->readingCond);
    }
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(this->writingCond);
        BOXEDWINE_CONDITION_SIGNAL_ALL(this->writingCond);
    }
}

#ifdef WIN32
PIP_ADAPTER_ADDRESSES getAdapterAddresses() {
    DWORD rv, size;
    PIP_ADAPTER_ADDRESSES adapter_addresses;

    rv = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_INCLUDE_PREFIX, NULL, NULL, &size);
    if (rv != ERROR_BUFFER_OVERFLOW) {
        fprintf(stderr, "GetAdaptersAddresses() failed...");
        return nullptr;
    }
    adapter_addresses = (PIP_ADAPTER_ADDRESSES)malloc(size);

    rv = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_INCLUDE_PREFIX, NULL, adapter_addresses, &size);
    if (rv != ERROR_SUCCESS) {
        fprintf(stderr, "GetAdaptersAddresses() failed...");
        free(adapter_addresses);
        return nullptr;
    }
    return adapter_addresses;
}

PIP_ADAPTER_ADDRESSES getAdapterAddress(const BString& name) {
    static PIP_ADAPTER_ADDRESSES addresses;
    
    if (!addresses) {
        addresses = getAdapterAddresses();
    }
    if (!addresses) {
        return nullptr;
    }
    if (name == "lo") {
        PIP_ADAPTER_ADDRESSES address = addresses;
        while (address) {
            if (address->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
                return address;
            }
            address = address->Next;
        }
    }
    return addresses;
}

#endif 
U16 emulatedFamilyFromHostFamily(U16 family) {
    switch (family) {
    case AF_INET:
        return K_AF_INET;
    case AF_INET6:
        return K_AF_INET6;
    default:
        return family; // hope for the best
    }
}

/*
struct sockaddr {
    short family;
    char data[14];
}

struct ifreq {
    char ifr_name[IFNAMSIZ]; // Interface name 
    union {
        struct sockaddr ifr_addr;
        struct sockaddr ifr_dstaddr;
        struct sockaddr ifr_broadaddr;
        struct sockaddr ifr_netmask;
        struct sockaddr ifr_hwaddr;
        short           ifr_flags;
        int             ifr_ifindex;
        int             ifr_metric;
        int             ifr_mtu;
        struct ifmap    ifr_map;
        char            ifr_slave[IFNAMSIZ];
        char            ifr_newname[IFNAMSIZ];
        char* ifr_data;
    };
};

struct ifconf {
    int                 ifc_len; // size of buffer 
    union {
        char* ifc_buf; // buffer address 
        struct ifreq* ifc_req; // array of structures 
    };
};
*/
#define K_IFNAMSIZ 16
#define K_IFREQ_SIZE 40

static const KEmulatedNetworkInterface* getInterfaceFromIfReq(KMemory* memory, U32 address) {
    return getEmulatedNetworkInterfaceByName(memory->readString(address));
}

static void writeIfReqSockAddr(KMemory* memory, U32 address, U32 ipv4) {
    writeEmulatedNetworkSockAddr(memory, address + K_IFNAMSIZ, ipv4);
}

static void writeIfReqNameAndAddr(KMemory* memory, U32 address, const KEmulatedNetworkInterface& iface) {
    memory->memset(address, 0, K_IFREQ_SIZE);
    memory->memcpy(address, iface.name, (U32)strlen(iface.name) + 1);
    writeIfReqSockAddr(memory, address, iface.ipv4);
}

U32 KNativeSocketObject::ioctl(KThread* thread, U32 request) {
    CPU* cpu = thread->cpu;
    if (request == 0x541b) {
        if (this->nativeSocket < 0) {
            thread->memory->writed(IOCTL_ARG1, 0);
            this->error = 0;
            return 0;
        }
#ifdef WIN32
        u_long value=0;
        U32 result = ioctlsocket(this->nativeSocket, FIONREAD, &value);
#else        
        int value=0;
        U32 result = ::ioctl(this->nativeSocket, FIONREAD, &value);        
#endif
        LOG_SOCK("  native socket: %x FIONREAD %d", nativeSocket, (int)value);
        if (result != 0) {
            std::shared_ptr< KNativeSocketObject> t = std::dynamic_pointer_cast<KNativeSocketObject>(shared_from_this());
            return handleNativeSocketError(t, true);
        }        
        this->error = 0;
        thread->memory->writed(IOCTL_ARG1, value);
        return 0;
    } else if (request == K_SIOCGIFCONF) {
        U32 address = IOCTL_ARG1;
        if (!address) {
            return -K_EFAULT;
        }
        U32 requestedLen = thread->memory->readd(address);
        U32 buf = thread->memory->readd(address + 4);
        if (!buf && requestedLen) {
            return -K_EFAULT;
        }

        const std::vector<KEmulatedNetworkInterface>& interfaces = getEmulatedNetworkInterfaces();
        U32 maxCount = requestedLen / K_IFREQ_SIZE;
        U32 count = std::min((U32)interfaces.size(), maxCount);
        for (U32 i = 0; i < count; i++) {
            writeIfReqNameAndAddr(thread->memory, buf + K_IFREQ_SIZE * i, interfaces[i]);
        }
        thread->memory->writed(address, count * K_IFREQ_SIZE);
        this->error = 0;
        return 0;
    } else if (request == 0x5421) {
        U32 address = IOCTL_ARG1;
        if (this->nativeSocket < 0) {
            U32 value = thread->memory->readd(address);
            blocking = value == 0;
            thread->memory->writed(IOCTL_ARG1, value);
            this->error = 0;
            return 0;
        }
#ifdef WIN32
        u_long value = thread->memory->readd(address);
        U32 result = ioctlsocket(this->nativeSocket, FIONBIO, &value);
#else        
        int value = thread->memory->readd(address);
        U32 result = ::ioctl(this->nativeSocket, FIONBIO, &value);
#endif
        LOG_SOCK("  native socket: %x FIONBIO %d", nativeSocket, (int)value);
        if (result != 0) {
            std::shared_ptr< KNativeSocketObject> t = std::dynamic_pointer_cast<KNativeSocketObject>(shared_from_this());
            return handleNativeSocketError(t, true);
        }
        blocking = value == 0;
        thread->memory->writed(IOCTL_ARG1, value);
        this->error = 0;
        return 0;
    } else if (request == K_SIOCGIFHWADDR) {
        U32 address = IOCTL_ARG1;
        const KEmulatedNetworkInterface* iface = getInterfaceFromIfReq(thread->memory, address);
        if (!iface) {
            return -K_ENODEV;
        }
        thread->memory->writew(address + K_IFNAMSIZ, iface->hardwareType);
        thread->memory->memcpy(address + K_IFNAMSIZ + 2, iface->mac, 6);
        thread->memory->memset(address + K_IFNAMSIZ + 8, 0, 8);
        return 0;
    } else if (request == K_SIOCGIFADDR || request == K_SIOCGIFBRDADDR || request == K_SIOCGIFNETMASK) {
        U32 address = IOCTL_ARG1;
        const KEmulatedNetworkInterface* iface = getInterfaceFromIfReq(thread->memory, address);
        if (!iface) {
            return -K_ENODEV;
        }
        if (request == K_SIOCGIFADDR) {
            writeIfReqSockAddr(thread->memory, address, iface->ipv4);
        } else if (request == K_SIOCGIFBRDADDR) {
            writeIfReqSockAddr(thread->memory, address, iface->broadcast ? iface->broadcast : iface->ipv4);
        } else {
            writeIfReqSockAddr(thread->memory, address, iface->netmask);
        }
        return 0;
    } else if (request == K_SIOCGIFFLAGS) {
        U32 address = IOCTL_ARG1;
        const KEmulatedNetworkInterface* iface = getInterfaceFromIfReq(thread->memory, address);
        if (!iface) {
            return -K_ENODEV;
        }
        thread->memory->writew(address + K_IFNAMSIZ, (U16)iface->flags);
        return 0;
    } else if (request == K_SIOCGIFMTU) {
        U32 address = IOCTL_ARG1;
        const KEmulatedNetworkInterface* iface = getInterfaceFromIfReq(thread->memory, address);
        if (!iface) {
            return -K_ENODEV;
        }
        thread->memory->writed(address + K_IFNAMSIZ, iface->mtu);
        return 0;
    } else if (request == K_SIOCGIFINDEX) {
        U32 address = IOCTL_ARG1;
        const KEmulatedNetworkInterface* iface = getInterfaceFromIfReq(thread->memory, address);
        if (!iface) {
            return -K_ENODEV;
        }
        thread->memory->writed(address + K_IFNAMSIZ, iface->index);
        return 0;
    } else if (request == K_SIOCGIWNAME) {
        return -K_EOPNOTSUPP;
    } else {
        kwarn_fmt("KNativeSocketObject::ioctl request=%x not implemented", request);
    }
    return -K_ENOTTY;
}

S64 KNativeSocketObject::seek(S64 pos) {
    return -K_ESPIPE;
}

S64 KNativeSocketObject::length() {
    return -1;
}

S64 KNativeSocketObject::getPos() {
    return 0;
}

void KNativeSocketObject::setBlocking(bool blocking) {
    this->blocking = blocking;
#ifdef BOXEDWINE_MULTI_THREADED
    if (this->nativeSocket >= 0) {
        setNativeBlocking(this->nativeSocket, blocking);
    }
#endif
    LOG_SOCK("  native socket: %x set blocking %s", nativeSocket, blocking?"true":"false");
}

bool KNativeSocketObject::isBlocking() {
    return this->blocking;
}

void KNativeSocketObject::setAsync(bool isAsync) {
    if (isAsync)
        kpanic("KNativeSocketObject::setAsync not implemented yet");
}

bool KNativeSocketObject::isAsync() {
    return false;
}

KFileLock* KNativeSocketObject::getLock(KFileLock* lock) {
    kdebug("KNativeSocketObject::getLock not implemented yet");
    return nullptr;
}

U32 KNativeSocketObject::setLock(KFileLock* lock, bool wait) {
    kdebug("KNativeSocketObject::setLock not implemented yet");
    return -1;
}

bool KNativeSocketObject::supportsLocks() {
    return false;
}

bool KNativeSocketObject::isOpen() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(connectMutex);
    return this->nativeSocket >= 0 && (this->type == K_SOCK_DGRAM || this->listening || this->connected || this->connectPending || this->connectInProgress);
}

// Called with connectMutex held. Reading native SO_ERROR can consume it, so retain
// the result until the guest reads SO_ERROR (or resumes a blocking ST connect).
void KNativeSocketObject::updateConnectStatus() {
    if (!this->connectPending || this->connectInProgress) {
        return;
    }
    fd_set writes = {}, errors = {};
    timeval nowait = {};
    FD_SET(this->nativeSocket, &writes);
    FD_SET(this->nativeSocket, &errors);
    if (::select(this->nativeSocket + 1, nullptr, &writes, &errors, &nowait) <= 0) {
        return;
    }
    int nativeError = 0;
    socklen_t len = sizeof(nativeError);
    if (::getsockopt(this->nativeSocket, SOL_SOCKET, SO_ERROR, (char*)&nativeError, &len) != 0) {
        return;
    }
    auto socket = std::dynamic_pointer_cast<KNativeSocketObject>(shared_from_this());
    this->connectError = nativeError ? -translateNativeSocketError(socket, nativeError) : 0;
    this->connectPending = false;
    this->connectFailed = this->connectError != 0;
    this->connected = !this->connectFailed;
    this->error = 0;
    if (this->connected) {
        recordEth0Rx(64);
    }
}

U32 KNativeSocketObject::getPollEvents(U32 events) {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(connectMutex);
    if (this->connectInProgress) {
        return 0;
    }
    updateConnectStatus();
    // A pending connect can fail between this check and the separate select
    // in isWriteReady(). Defer readiness until we have captured SO_ERROR.
    if (this->connectPending) {
        return 0;
    }
    if (this->connectFailed) {
        // Winsock puts a failed nonblocking connect in exceptfds, not writefds.
        // Linux reports POLLERR/POLLHUP and requested read/write readiness. Wine
        // needs this to finish PhysX's refused connection in Vantage CPU test 2.
        return (this->connectError ? K_POLLERR : 0) | K_POLLHUP | (events & (K_POLLIN | K_POLLOUT));
    }
    return KObject::getPollEvents(events);
}

bool KNativeSocketObject::isPriorityReadReady() {
    if (this->nativeSocket < 0) {
        return false;
    }
    fd_set          sready = {};
    struct timeval  nowait = { 0 };

    FD_ZERO(&sready);
    FD_SET(this->nativeSocket, &sready);

    ::select(this->nativeSocket + 1, nullptr, nullptr, &sready, &nowait);
    bool result = FD_ISSET(this->nativeSocket, &sready) != 0;
    if (result) {
        this->error = 0;
    }
    return result;
}

bool KNativeSocketObject::isReadReady() {
    if (this->nativeSocket < 0) {
        return false;
    }
    fd_set          sready = {};
    struct timeval  nowait = { 0 };

    FD_ZERO(&sready);
    FD_SET(this->nativeSocket, &sready);

    ::select(this->nativeSocket + 1, &sready, nullptr, nullptr, &nowait);
    bool result = FD_ISSET(this->nativeSocket, &sready) != 0;    
    if (result) {        
        LOG_SOCK("%x native socket: %x isReadReady result=%x", KThread::currentThread()->id, nativeSocket, result);
        this->error = 0;
    }
    return result;
}

bool KNativeSocketObject::isWriteReady() {
    if (this->nativeSocket < 0) {
        return false;
    }
    fd_set          sready = {};
    struct timeval  nowait = { 0 };

    FD_ZERO(&sready);
    FD_SET(this->nativeSocket, &sready);

    ::select(this->nativeSocket + 1, nullptr, &sready, nullptr, &nowait);
    bool result = FD_ISSET(this->nativeSocket, &sready) != 0;
    if (result) {
        this->error = 0;
    }
    return result;
}

void KNativeSocketObject::waitForEvents(BOXEDWINE_CONDITION& parentCondition, U32 events) {
    if (this->nativeSocket < 0) {
        if (events == 0) {
            removeWaitingSocket(this->nativeSocket);
        }
        return;
    }
    if (events & K_POLLIN) {
        BOXEDWINE_CONDITION_ADD_PARENT(this->readingCond, parentCondition);
    } else {
        BOXEDWINE_CONDITION_REMOVE_PARENT(this->readingCond, parentCondition);
    }
    if (events & K_POLLOUT) {
        BOXEDWINE_CONDITION_ADD_PARENT(this->writingCond, parentCondition);
    } else {
        BOXEDWINE_CONDITION_REMOVE_PARENT(this->writingCond, parentCondition);
    }
    if (events == 0) {
        removeWaitingSocket(this->nativeSocket);
    } else {
        std::shared_ptr< KNativeSocketObject> t = std::dynamic_pointer_cast<KNativeSocketObject>(shared_from_this());
        addWaitingNativeSocket(t);
    }
}

U32 KNativeSocketObject::writeNative(U8* buffer, U32 len) {
    if (this->nativeSocket < 0) {
        return nativeNetworkUnavailable(this);
    }
    S32 result = (S32)::send(this->nativeSocket, (const char*)buffer, len, 0);
    LOG_SOCK("native socket: %x writeNative len=%d result=%x", nativeSocket, len, result);
    if (result>=0) {
        recordEth0Tx(result);
        this->error = 0;
        return result;
    }
    std::shared_ptr< KNativeSocketObject> t = std::dynamic_pointer_cast<KNativeSocketObject>(shared_from_this());
    return handleNativeSocketError(t, true);
}

U32 KNativeSocketObject::readNative(U8* buffer, U32 len) {
    if (this->nativeSocket < 0) {
        return nativeNetworkUnavailable(this);
    }
    BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(readingCond);
    S32 result = (S32)::recv(this->nativeSocket, (char*)buffer, len, 0);

    LOG_SOCK("%x native socket: %x readNative len=%d result=%x", KThread::currentThread()->id, nativeSocket, len, result);
    if (result>=0) {
        recordEth0Rx(result);
        this->error = 0;
        return result;
    }
    std::shared_ptr< KNativeSocketObject> t = std::dynamic_pointer_cast<KNativeSocketObject>(shared_from_this());
    return handleNativeSocketError(t, false);
}

U32 KNativeSocketObject::stat(KProcess* process, U32 address, bool is64) {
    KSystem::writeStat(process, B(""), address, is64, 1, 0, K_S_IFSOCK|K__S_IWRITE|K__S_IREAD, 0, 0, 4096, 0, 0, 1);
    return 0;
}

U32 KNativeSocketObject::map(KThread* thread, U32 address, U32 len, S32 prot, S32 flags, U64 off) {
    return 0;
}

bool KNativeSocketObject::canMap() {
    return false;
}

BString KNativeSocketObject::selfFd() {
    return B("socket:[")+this->nativeSocket+B("]"); // :TODO: should be inode
}

static void readSockAddrIn(struct sockaddr_in* addr, KMemory* memory, U32 address) {
    addr->sin_family = AF_INET;
    memory->memcpy(&addr->sin_port, address+2, 2);
    memory->memcpy(&addr->sin_addr, address+4, 4);
}
    
static void writeSockAddrIn(struct sockaddr_in* addr, KMemory* memory, U32 address) {
    memory->writew(address, AF_INET);
    memory->memcpy(address+2, &addr->sin_port, 2);
    memory->memcpy(address+4, &addr->sin_addr, 4);
}
    
U32 KNativeSocketObject::bind(KThread* thread, const KFileDescriptorPtr& fd, U32 address, U32 len) {
    KMemory* memory = thread->memory;

    U32 family = memory->readw(address);
    if (family == K_AF_INET) {
        if (this->nativeSocket < 0) {
            return nativeNetworkUnavailable(this);
        }
        if (fd->kobject->type!=KTYPE_NATIVE_SOCKET) {
            return -K_ENOTSOCK;
        }
        struct sockaddr_in addr = {0};
        readSockAddrIn(&addr, memory, address);
        int result = ::bind(this->nativeSocket, (struct sockaddr*)&addr, sizeof(struct sockaddr_in));
        LOG_SOCK("native socket: %x bind result=%x", nativeSocket, result);
        if (result == 0) {
            this->error = 0;
            return 0;
        }
        std::shared_ptr< KNativeSocketObject> t = std::dynamic_pointer_cast<KNativeSocketObject>(shared_from_this());
        return handleNativeSocketError(t, false);
    }
    return -K_EAFNOSUPPORT;
}

U32 KNativeSocketObject::connect(KThread* thread, const KFileDescriptorPtr& fd, U32 address, U32 len) {
    if (this->nativeSocket < 0) {
        return nativeNetworkUnavailable(this);
    }
    char buffer[1024] = {};
    U32 result = 0;
    KMemory* memory = thread->memory;

    std::shared_ptr< KNativeSocketObject> t = std::dynamic_pointer_cast<KNativeSocketObject>(shared_from_this());
#ifndef BOXEDWINE_MULTI_THREADED    
    if (this->connecting) {
        updateConnectStatus();
        if (!this->connectPending) {
            result = -this->connectError;
            this->connectError = 0;
            this->connecting = false;
            removeWaitingSocket(this->nativeSocket);
            return result;
        }
        addWaitingNativeSocket(t);
        BOXEDWINE_CONDITION_LOCK(this->writingCond);
        BOXEDWINE_CONDITION_WAIT(this->writingCond);
        BOXEDWINE_CONDITION_UNLOCK(this->writingCond);
    }
#endif
    if (len > sizeof(buffer)) {
        return -K_EINVAL;
	}
    memory->memcpy(buffer, address, len);

    U16 family = memory->readw(address);
    struct sockaddr* addr = nullptr;
    sockaddr_in addr_in = {0};
    U32 addrLen = len;
    if (family == K_AF_INET) {
        readSockAddrIn(&addr_in, memory, address);
        addr = (struct sockaddr*)&addr_in;
        addrLen = sizeof(struct sockaddr_in);
        if (memory->readb(address + 4) == 127 && memory->readb(address + 5) == 0 && memory->readb(address + 6) == 0 && memory->readb(address + 7) == 1) {
            U16 port = memory->readb(address + 3) | (((U32)memory->readb(address + 2)) << 8);
            if (port == 631) {
                // wine seems to try and connect to a print server, if we are running on Linux it hangs while trying to read.  That is probably a bug, for now just prevent the connection.
                return -K_ECONNREFUSED;
            }
        }
    } else {
        addr = (struct sockaddr*)buffer;
    }

    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(connectMutex);
        if (this->connectInProgress) {
            return -K_EALREADY;
        }
        this->connectInProgress = true;
        this->connectError = 0;
        this->connectFailed = false;
    }
    // A blocking host connect must not hold up poll (including timeout=0) or
    // SO_ERROR. Keep those callers from consuming completion until it returns.
#ifdef __TEST
    if (testBeforeNativeConnect) {
        testBeforeNativeConnect();
    }
#endif
    int r = ::connect(this->nativeSocket, addr, addrLen);
#ifdef WIN32
    int nativeError = r < 0 ? WSAGetLastError() : 0;
#else
    int nativeError = r < 0 ? errno : 0;
#endif
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(connectMutex);
    this->connectInProgress = false;
    LOG_SOCK("native socket: %x connect %s result=%x", nativeSocket, socketAddressName(thread->memory, address, len).c_str(), r);
    if (r == 0) {
        this->error = 0;
        this->connectPending = false;
        this->connecting = false;
        this->connected = true;
        recordEth0Tx(64);
        recordEth0Rx(64);
        return 0;
    }
    result = handleNativeSocketError(t, true, nativeError);
    if ((S32)result == -K_EWOULDBLOCK) {
        result = -K_EINPROGRESS;
        t->error = K_EINPROGRESS;
    }
    if ((S32)result == -K_EINPROGRESS || (S32)result == -K_WAIT) {
        recordEth0Tx(64);
        this->connectPending = true;
    }
#ifndef BOXEDWINE_MULTI_THREADED
    if (this->connectPending && this->blocking) {
        this->connecting = true;
        if (result != (U32)-K_WAIT) {
            addWaitingNativeSocket(t);
            BOXEDWINE_CONDITION_LOCK(this->writingCond);
            BOXEDWINE_CONDITION_WAIT(this->writingCond);
            BOXEDWINE_CONDITION_UNLOCK(this->writingCond);
        }
    }
#endif
    return result;
}

U32 KNativeSocketObject::listen(KThread* thread, const KFileDescriptorPtr& fd, U32 backlog) {
    if (this->nativeSocket < 0) {
        return nativeNetworkUnavailable(this);
    }
    S32 result = ::listen(this->nativeSocket, backlog);
    LOG_SOCK("native socket: %x list result=%x", nativeSocket, result);
    if (result>=0) {
        this->listening = true;
        this->error = 0;
        return result;
    }
    this->listening = false;
    std::shared_ptr< KNativeSocketObject> t = std::dynamic_pointer_cast<KNativeSocketObject>(shared_from_this());
    return handleNativeSocketError(t, false);
}

U32 KNativeSocketObject::accept(KThread* thread, const KFileDescriptorPtr& fd, U32 address, U32 len, U32 flags) {
    if (this->nativeSocket < 0) {
        return nativeNetworkUnavailable(this);
    }
    struct sockaddr_in addr = {};
    socklen_t addrlen = sizeof(struct sockaddr);
    KMemory* memory = thread->memory;
    readSockAddrIn(&addr, memory, address);
    S32 result = (S32)::accept(this->nativeSocket, (struct sockaddr*)&addr, &addrlen);
    LOG_SOCK("native socket: %x listen result=%x", nativeSocket, result);

    if (result>=0) {
        std::shared_ptr<KNativeSocketObject> s = std::make_shared<KNativeSocketObject>(this->domain, this->type, this->protocol);
        KFileDescriptorPtr resultFD = KThread::currentThread()->process->allocFileDescriptor(s, K_O_RDWR, 0, -1, 0);

        if (flags & FD_CLOEXEC) {
            resultFD->descriptorFlags|=FD_CLOEXEC;
        }
        if (flags & K_O_NONBLOCK) {
            resultFD->kobject->setBlocking(false);
        }

        s->nativeSocket = result;
        s->connected = true;
        s->error = 0;
#ifndef BOXEDWINE_MULTI_THREADED
        setNativeBlocking(result, false);
#endif

        if (address) {
            writeSockAddrIn(&addr, memory, address);
        }
        if (len) {
            memory->writed(len, 16);
        }
        this->error = 0;
        return resultFD->handle;
    }
    std::shared_ptr< KNativeSocketObject> t = std::dynamic_pointer_cast<KNativeSocketObject>(shared_from_this());
    return handleNativeSocketError(t, false);
}
    
U32 KNativeSocketObject::getsockname(KThread* thread, const KFileDescriptorPtr& fd, U32 address, U32 plen) {
    if (this->nativeSocket < 0) {
        return nativeNetworkUnavailable(this);
    }
    KMemory* memory = thread->memory;

    //socklen_t len = (socklen_t)memory->readd( plen);
    struct sockaddr_in addr = {0};
    socklen_t nativeLen = sizeof(struct sockaddr_in);
    U32 result = ::getsockname(this->nativeSocket, (struct sockaddr*)&addr, &nativeLen);
    if (result) {
        std::shared_ptr< KNativeSocketObject> t = std::dynamic_pointer_cast<KNativeSocketObject>(shared_from_this());
        result = handleNativeSocketError(t, false);
    } else {
        writeSockAddrIn(&addr, memory, address);
        memory->writed(plen, 16);
        this->error = 0;
    }
    return result;
}

U32 KNativeSocketObject::getpeername(KThread* thread, const KFileDescriptorPtr& fd, U32 address, U32 plen) {
    if (this->nativeSocket < 0) {
        return nativeNetworkUnavailable(this);
    }
    KMemory* memory = thread->memory;
    //socklen_t len = (socklen_t)memory->readd( plen);
    struct sockaddr_in addr = {0};
    socklen_t nativeLen = sizeof(struct sockaddr_in);
    
    S32 result = ::getpeername(this->nativeSocket, (struct sockaddr*)&addr, &nativeLen);
    if (result==0) {
        writeSockAddrIn(&addr, memory, address);
        memory->writed(plen, 16);
        this->error = 0;
    } else {
        std::shared_ptr< KNativeSocketObject> t = std::dynamic_pointer_cast<KNativeSocketObject>(shared_from_this());
        result = handleNativeSocketError(t, false);
    }
    return result;
}

U32 KNativeSocketObject::shutdown(KThread* thread, const KFileDescriptorPtr& fd, U32 how) {
    LOG_SOCK("native socket: %x shutdown", nativeSocket);
    if (this->nativeSocket < 0) {
        return nativeNetworkUnavailable(this);
    }
    if (::shutdown(this->nativeSocket, how) == 0)
        return 0;
    return -1;
}

U32 KNativeSocketObject::setsockopt(KThread* thread, const KFileDescriptorPtr& fd, U32 level, U32 name, U32 value, U32 len) {
    KMemory* memory = thread->memory;

    LOG_SOCK("%x native socket: %x setsockopt level=%x name=%x value=%x", thread->id, nativeSocket, level, name, memory->readd(value));
    if (this->nativeSocket < 0) {
        if (level == K_SOL_SOCKET) {
            if (name == K_SO_RCVBUF) {
                if (len != 4) {
                    kpanic("KNativeSocketObject::setsockopt SO_RCVBUF expecting len of 4");
                }
                this->recvLen = memory->readd(value);
            } else if (name == K_SO_SNDBUF) {
                if (len != 4) {
                    kpanic("KNativeSocketObject::setsockopt SO_SNDBUF expecting len of 4");
                }
                this->sendLen = memory->readd(value);
            }
            this->error = 0;
            return 0;
        }
        if (level == K_IPPROTO_IP || level == K_IPPROTO_TCP) {
            this->error = 0;
            return 0;
        }
        return -K_EINVAL;
    }
    if (level == K_IPPROTO_IP) {
        U32 v = 0;
        switch (name) {
        case K_IP_MTU_DISCOVER:
            if (len != 4)
                kpanic("KNativeSocketObject::setsockopt K_IP_MULTICAST_TTL expecting len of 4");
            v = memory->readd(value);
#if defined(IP_MTU_DISCOVER) && defined(IP_PMTUDISC_DO) && defined(IP_PMTUDISC_DONT)
            ::setsockopt(this->nativeSocket, IPPROTO_IP, IP_MTU_DISCOVER, (const char*)&v, 4);
#endif
            break;
        case K_IP_TOS: 
            if (len != 4)
                kpanic("KNativeSocketObject::setsockopt K_IP_TOS expecting len of 4");
            v = memory->readd(value);
            ::setsockopt(this->nativeSocket, IPPROTO_IP, IP_TOS, (const char*)&v, 4);
            break;
        case K_IP_RECVTOS:
            if (len != 4)
                kpanic("KNativeSocketObject::setsockopt K_IP_RECVTOS expecting len of 4");
            v = memory->readd(value);
            ::setsockopt(this->nativeSocket, IPPROTO_IP, IP_RECVTOS, (const char*)&v, 4);
            break;
        case K_IP_RECVERR:
            if (len != 4)
                kpanic("KNativeSocketObject::setsockopt K_IP_RECVERR expecting len of 4");
            v = memory->readd(value);
#ifdef IP_RECVERR
            ::setsockopt(this->nativeSocket, IPPROTO_IP, IP_RECVERR, (const char*)&v, 4);
#endif
            break;
        default:
            kwarn_fmt("KNativeSocketObject::setsockopt IPPROTO_IP name %d not implemented", name);
            return -K_EINVAL;
        }
    }
    else if (level == K_IPPROTO_TCP) {
        U32 v = 0;
        switch (name) {
        case K_TCP_NODELAY:
            if (len != 4) {
                kpanic("KNativeSocketObject::setsockopt TCP_NODELAY expecting len of 4");
            }
            v = memory->readd(value);
            ::setsockopt(this->nativeSocket, IPPROTO_TCP, TCP_NODELAY, (const char*)&v, 4);
            break;
        case K_TCP_KEEPIDLE:
            if (len != 4) {
                kpanic("KNativeSocketObject::setsockopt TCP_KEEPIDLE expecting len of 4");
            }
            v = memory->readd(value);
            ::setsockopt(this->nativeSocket, IPPROTO_TCP, TCP_KEEPIDLE, (const char*)&v, 4);
            break;
        case K_TCP_KEEPINTVL:
            if (len != 4) {
                kpanic("KNativeSocketObject::setsockopt TCP_KEEPINTVL expecting len of 4");
            }
            v = memory->readd(value);
            ::setsockopt(this->nativeSocket, IPPROTO_TCP, TCP_KEEPINTVL, (const char*)&v, 4);
            break;
        case K_TCP_SYNCNT:
#ifdef TCP_SYNCNT
            if (len != 4) {
                kpanic("KNativeSocketObject::setsockopt TCP_SYNCNT expecting len of 4");
            }
            v = memory->readd(value);
            ::setsockopt(this->nativeSocket, IPPROTO_TCP, TCP_SYNCNT, (const char*)&v, 4);
#endif
            break;
        default:
            kwarn_fmt("KNativeSocketObject::setsockopt IPPROTO_TCP name %d not implemented", name);
            return -K_EINVAL;
        }
    } else if (level == K_SOL_SOCKET) {
        U32 v = 0;
        switch (name) {
            case K_SO_RCVBUF:
                if (len!=4)
                    kpanic("KNativeSocketObject::setsockopt SO_RCVBUF expecting len of 4");
                this->recvLen = memory->readd(value);
                ::setsockopt(this->nativeSocket, SOL_SOCKET, SO_RCVBUF, (const char*)&this->recvLen, 4);
                break;
            case K_SO_SNDBUF:
                if (len != 4)
                    kpanic("KNativeSocketObject::setsockopt SO_SNDBUF expecting len of 4");
                this->sendLen = memory->readd(value);
                ::setsockopt(this->nativeSocket, SOL_SOCKET, SO_SNDBUF, (const char*)&this->sendLen, 4);
                break;
            case K_SO_SNDTIMEO:            
                if (len != 8) {
                    kpanic("KNativeSocketObject::setsockopt SO_SNDTIMEO expecting len of 8");
                }
                {
#ifdef BOXEDWINE_MSVC
                    U32 sec = memory->readd(value);
                    U32 usec = memory->readd(value+4);
                    DWORD v = sec * 1000 + usec / 1000;
                    len = 4;
#else
                    struct timeval v;
                    v.tv_usec = memory->readd(value+4);
                    v.tv_sec = memory->readd(value);
                    len = sizeof(struct timeval);
#endif
                    ::setsockopt(this->nativeSocket, SOL_SOCKET, SO_SNDTIMEO, (const char*)&v, len);
                }
                break;
            case K_SO_RCVTIMEO:
                if (len != 8) {
                    kpanic("KNativeSocketObject::setsockopt SO_RCVTIMEO expecting len of 8");
                }
                {
#ifdef BOXEDWINE_MSVC
                    U32 sec = memory->readd(value);
                    U32 usec = memory->readd(value + 4);
                    DWORD v = sec * 1000 + usec / 1000;
                    len = 4;
#else
                    struct timeval v;
                    v.tv_usec = memory->readd(value + 4);
                    v.tv_sec = memory->readd(value);
                    len = sizeof(struct timeval);
#endif
                    ::setsockopt(this->nativeSocket, SOL_SOCKET, SO_RCVTIMEO, (const char*)&v, len);
                }
                break;
            case K_SO_TIMESTAMP:
                break;
            case K_SO_KEEPALIVE:
                if (len != 4)
                    kpanic("KNativeSocketObject::setsockopt SO_KEEPALIVE expecting len of 4");
                v = memory->readd(value);
                ::setsockopt(this->nativeSocket, SOL_SOCKET, SO_KEEPALIVE, (const char*)&v, 4);
                break;
            case K_SO_OOBINLINE:
                if (len != 4)
                    kpanic("KNativeSocketObject::setsockopt SO_OOBINLINE expecting len of 4");
                v = memory->readd(value);
                ::setsockopt(this->nativeSocket, SOL_SOCKET, SO_OOBINLINE, (const char*)&v, 4);
                break;
            case K_SO_BROADCAST:
                if (len != 4)
                    kpanic("KNativeSocketObject::setsockopt SO_BROADCAST expecting len of 4");
                v = memory->readd(value);
                ::setsockopt(this->nativeSocket, SOL_SOCKET, SO_BROADCAST, (const char*)&v, 4);
                break;
            case K_SO_REUSEADDR:
                if (len != 4) {
                    kpanic("KNativeSocketObject::setsockopt SO_REUSEADDR expecting len of 4");
                }
                v = memory->readd(value);
                ::setsockopt(this->nativeSocket, SOL_SOCKET, SO_REUSEADDR, (const char*)&v, 4);
                break;
            case K_SO_LINGER: // steam installer triggered this
                if (len != 8) {
                    kpanic("KNativeSocketObject::setsockopt SO_LINGER expecting len of 8");
                }
                {
                    struct linger l;
                    l.l_onoff = memory->readd(value);
                    l.l_linger = memory->readd(value + 4);
                    ::setsockopt(this->nativeSocket, SOL_SOCKET, SO_LINGER, (const char*)&l, 8);
                }
                break;
            default:
                kwarn_fmt("KNativeSocketObject::setsockopt SOL_SOCKET name %d not implemented", name);
                return -K_EINVAL;
        }
    } else {
        kwarn_fmt("KNativeSocketObject::setsockopt level %d not implemented", level);
        return -K_EINVAL;
    }
    this->error = 0;
    return 0;
}

U32 KNativeSocketObject::getsockopt(KThread* thread, const KFileDescriptorPtr& fd, U32 level, U32 name, U32 value, U32 len_address) {
    KMemory* memory = thread->memory;
    socklen_t len = (socklen_t)memory->readd(len_address);
    S32 result = 0;
    U32 retrievedValue = 0;

    if (this->nativeSocket < 0) {
        if (level != K_SOL_SOCKET) {
            return -K_EINVAL;
        }
        if (name == K_SO_RCVBUF) {
            if (len != 4) {
                kpanic("KNativeSocketObject::getsockopt SO_RCVBUF expecting len of 4");
            }
            retrievedValue = this->recvLen;
            memory->writed(value, retrievedValue);
        } else if (name == K_SO_SNDBUF) {
            if (len != 4) {
                kpanic("KNativeSocketObject::getsockopt SO_SNDBUF expecting len of 4");
            }
            retrievedValue = this->sendLen;
            memory->writed(value, retrievedValue);
        } else if (name == K_SO_ERROR) {
            if (len != 4) {
                kpanic("KNativeSocketObject::getsockopt SO_ERROR expecting len of 4");
            }
            memory->writed(value, this->error);
            retrievedValue = this->error;
        } else if (name == K_SO_TYPE) {
            if (len != 4) {
                kpanic("KNativeSocketObject::getsockopt SO_TYPE expecting len of 4");
            }
            retrievedValue = this->type;
            memory->writed(value, retrievedValue);
        } else if (name == K_SO_ACCEPTCONN || name == K_SO_BROADCAST || name == K_SO_OOBINLINE) {
            if (len != 4) {
                kpanic("KNativeSocketObject::getsockopt boolean option expecting len of 4");
            }
            retrievedValue = name == K_SO_ACCEPTCONN && this->listening ? 1 : 0;
            memory->writed(value, retrievedValue);
        } else if (name == K_SO_PROTOCOL) {
            if (len != 4) {
                kpanic("KNativeSocketObject::getsockopt SO_PROTOCOL expecting len of 4");
            }
            retrievedValue = this->protocol;
            memory->writed(value, retrievedValue);
        } else if (name == K_SO_RCVTIMEO || name == K_SO_SNDTIMEO) {
            if (len != 8) {
                kpanic("KNativeSocketObject::getsockopt timeout expecting len of 8");
            }
            memory->writed(value, 0);
            memory->writed(value + 4, 0);
        } else {
            return -K_EINVAL;
        }
        memory->writed(len_address, len);
        this->error = 0;
        return 0;
    }

    if (level == K_SOL_SOCKET) {
        if (name == K_SO_RCVBUF) {
            if (len!=4)
                kpanic("KNativeSocketObject::getsockopt SO_RCVBUF expecting len of 4");
            result = ::getsockopt(this->nativeSocket, SOL_SOCKET, SO_RCVBUF, (char*)&retrievedValue, &len);
            if (!result) {
                memory->writed(value, retrievedValue);
            }
        } else if (name == K_SO_SNDBUF) {
            if (len != 4)
                kpanic("KNativeSocketObject::getsockopt SO_SNDBUF expecting len of 4");
            result = ::getsockopt(this->nativeSocket, SOL_SOCKET, SO_SNDBUF, (char*)&retrievedValue, &len);
            if (!result) {
                memory->writed(value, retrievedValue);
            }
        } else if (name == K_SO_ERROR) {
            if (len != 4)
                kpanic("KNativeSocketObject::getsockopt SO_ERROR expecting len of 4");
            BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(connectMutex);
            updateConnectStatus();
            if (this->connectError) {
                retrievedValue = this->connectError;
                this->connectError = 0;
            } else if (!this->connectPending && !this->connectFailed && !this->connectInProgress) {
                // Winsock retains a failed connect's SO_ERROR even after it was
                // read; Linux clears it. Do not expose the consumed error again.
                int nativeError = 0;
                result = ::getsockopt(this->nativeSocket, SOL_SOCKET, SO_ERROR, (char*)&nativeError, &len);
                if (!result && nativeError) {
                    auto socket = std::dynamic_pointer_cast<KNativeSocketObject>(shared_from_this());
                    retrievedValue = -translateNativeSocketError(socket, nativeError);
                }
            }
            if (!result) {
                memory->writed(value, retrievedValue);
            }
        } else if (name == K_SO_TYPE) { 
            if (len != 4)
                kpanic("KNativeSocketObject::getsockopt K_SO_TYPE expecting len of 4");
            memory->writed(value, this->type);
            retrievedValue = this->type;
        } else if (name == K_SO_OOBINLINE) {
            if (len != 4)
                kpanic("KNativeSocketObject::getsockopt SO_OOBINLINE expecting len of 4");
            result = ::getsockopt(this->nativeSocket, SOL_SOCKET, SO_OOBINLINE, (char*)&retrievedValue, &len);
            if (!result) {
                retrievedValue = retrievedValue ? 1 : 0;
                memory->writed(value, retrievedValue);
            }
        } else if (name == K_SO_BROADCAST) {
            if (len != 4)
                kpanic("KNativeSocketObject::getsockopt SO_BROADCAST expecting len of 4");
            result = ::getsockopt(this->nativeSocket, SOL_SOCKET, SO_BROADCAST, (char*)&retrievedValue, &len);
            if (!result) {
                retrievedValue = retrievedValue ? 1 : 0;
                memory->writed(value, retrievedValue);
            }
        } else if (name == K_SO_RCVTIMEO) {
            if (len != 8)
                kpanic("KNativeSocketObject::getsockopt SO_RCVTIMEO expecting len of 8");            
#ifdef BOXEDWINE_MSVC            
            len = 4;
            DWORD v = 0;
            result = ::getsockopt(this->nativeSocket, SOL_SOCKET, SO_RCVTIMEO, (char*)&v, &len);

            U32 sec = v / 1000;
            U32 usec = (v % 1000) * 1000;
#else
            struct timeval v;
            len = sizeof(struct timeval);
            result = ::getsockopt(this->nativeSocket, SOL_SOCKET, SO_RCVTIMEO, (char*)&v, &len);

            U32 sec = (U32)v.tv_sec;
            U32 usec = (U32)v.tv_usec;
#endif
            if (!result) {
                retrievedValue = sec;
                memory->writed(value, sec);
                memory->writed(value + 4, usec);
            }
        } else if (name == K_SO_SNDTIMEO) {
            if (len != 8)
                kpanic("KNativeSocketObject::getsockopt SO_SNDTIMEO expecting len of 8");
#ifdef BOXEDWINE_MSVC            
            len = 4;
            DWORD v = 0;
            result = ::getsockopt(this->nativeSocket, SOL_SOCKET, SO_SNDTIMEO, (char*)&v, &len);

            U32 sec = v / 1000;
            U32 usec = (v % 1000) * 1000;
#else
            struct timeval v;
            len = sizeof(struct timeval);
            result = ::getsockopt(this->nativeSocket, SOL_SOCKET, SO_SNDTIMEO, (char*)&v, &len);

            U32 sec = (U32)v.tv_sec;
            U32 usec = (U32)v.tv_usec;
#endif
            if (!result) {
                retrievedValue = sec;
                memory->writed(value, sec);
                memory->writed(value + 4, usec);
            }
        } else if (name == K_SO_BROADCAST) {
            if (len != 4)
                kpanic("KNativeSocketObject::getsockopt SO_BROADCAST expecting len of 4");
            result = ::getsockopt(this->nativeSocket, SOL_SOCKET, SO_BROADCAST, (char*)&retrievedValue, &len);
            if (!result) {
                memory->writed(value, retrievedValue);
            }
        } else if (name == K_SO_ACCEPTCONN) {
            if (len != 4)
                kpanic("KNativeSocketObject::getsockopt SO_ACCEPTCONN expecting len of 4");
            result = ::getsockopt(this->nativeSocket, SOL_SOCKET, SO_ACCEPTCONN, (char*)&retrievedValue, &len);
            if (!result) {
                memory->writed(value, retrievedValue);
            }
        } else if (name == K_SO_PROTOCOL) {
            if (len != 4)
                kpanic("KNativeSocketObject::getsockopt SO_PROTOCOL expecting len of 4");
            if (!result) {
                memory->writed(value, protocol);
            }
        } else if (name == K_SO_TYPE) {
            if (len != 4)
                kpanic("KNativeSocketObject::getsockopt SO_TYPE expecting len of 4");
            if (!result) {
                memory->writed(value, type);
            }
        } else {
            kwarn_fmt("KNativeSocketObject::getsockopt name %d not implemented", name);
            return -K_EINVAL;
        }
    } else {
        kwarn_fmt("KNativeSocketObject::getsockopt level %d not implemented", level);
        return -K_EINVAL;
    }
    LOG_SOCK("%x native socket: %x getsockopt level=%x name=%x value=%x result=%x", thread->id, nativeSocket, level, name, retrievedValue, result);
    if (result != 0) {
        std::shared_ptr< KNativeSocketObject> t = std::dynamic_pointer_cast<KNativeSocketObject>(shared_from_this());
        return handleNativeSocketError(t, true);
    }
    this->error = 0;
    return (U32)result;
}

U32 KNativeSocketObject::sendmsg(KThread* thread, const KFileDescriptorPtr& fd, U32 address, U32 flags) {
    if (this->nativeSocket < 0) {
        return nativeNetworkUnavailable(this);
    }
    MsgHdr hdr = {};
    KMemory* memory = thread->memory;
    readMsgHdr(thread, address, &hdr);

    if (hdr.msg_control) {
        CMsgHdr cmsg;			

        readCMsgHdr(thread, hdr.msg_control, &cmsg);
        if (cmsg.cmsg_level != K_SOL_SOCKET) {
            kwarn_fmt("KNativeSocketObject::sendmsg control level %d not implemented", cmsg.cmsg_level);
        } else if (cmsg.cmsg_type != K_SCM_RIGHTS) {
            kwarn_fmt("KNativeSocketObject::sendmsg control type %d not implemented", cmsg.cmsg_level);
        } else if ((cmsg.cmsg_len & 3) != 0) {
            kwarn_fmt("KNativeSocketObject::sendmsg control len %d not implemented", cmsg.cmsg_len);
        }
        if (hdr.msg_controllen>0) {
            kwarn("KNativeSocketObject::sendmsg does not support sending file handles");
        }				
    }
    U32 len = 0;
    for (U32 i=0;i<hdr.msg_iovlen;i++) {
        len += memory->readd(hdr.msg_iov + 8 * i + 4);
    }
    U8* buffer = new U8[len];
    len = 0;
    for (U32 i = 0; i < hdr.msg_iovlen; i++) {
        U32 p = memory->readd(hdr.msg_iov + 8 * i);
        U32 toCopy = memory->readd(hdr.msg_iov + 8 * i + 4);
        memory->memcpy(buffer + len, p, toCopy);
        len += toCopy;
    }
    struct sockaddr_in dest = {0};
    U32 destLen = 0;
    if (hdr.msg_namelen) {
        destLen = (U32)sizeof(struct sockaddr_in);
        readSockAddrIn(&dest, memory, hdr.msg_name);
    }

    U32 nativeFlags = 0;
    if (flags & K_MSG_OOB)
        nativeFlags |= MSG_OOB;
    flags &= ~K_MSG_NOSIGNAL;
    if (flags & (~1)) {
        kwarn_fmt("KNativeSocketObject::sendmsg unsupported flags: %d", flags);
    }

    U32 result;
    if (hdr.msg_namelen) {
        result = (U32)::sendto(this->nativeSocket, (const char*)buffer, len, nativeFlags, destLen == 0 ? nullptr : (struct sockaddr*)&dest, destLen);
    } else {
        result = (U32)::send(this->nativeSocket, (const char*)buffer, len, nativeFlags);
    }
    LOG_SOCK("%x native socket: %x sendmsg msg_name=%x msg_namelen=%x result=%x", thread->id, nativeSocket, hdr.msg_name, hdr.msg_namelen, result);
    delete[] buffer;
    if ((S32)result >= 0) {
        recordEth0Tx(result);
        this->error = 0;
        return result;
    }
    std::shared_ptr< KNativeSocketObject> t = std::dynamic_pointer_cast<KNativeSocketObject>(shared_from_this());
    return handleNativeSocketError(t, true);
}

U32 KNativeSocketObject::recvmsg(KThread* thread, const KFileDescriptorPtr& fd, U32 address, U32 flags) {
    if (this->nativeSocket < 0) {
        return nativeNetworkUnavailable(this);
    }
    BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(readingCond);
    KMemory* memory = thread->memory;
    MsgHdr hdr = { 0 };
    U32 nativeFlags = 0;
    if (flags) {
        if (flags & K_MSG_PEEK) {
            nativeFlags |= MSG_PEEK;
            flags &= ~K_MSG_PEEK;
        }
        if (flags & K_MSG_OOB) {
            nativeFlags |= MSG_OOB;
            flags &= ~K_MSG_OOB;
        }
        if (flags) {
            kwarn_fmt("KNativeSocketObject::recvmsg unhandled flag %x", flags);
        }
    }
    readMsgHdr(thread, address, &hdr);    

    U64 totalLen = 0;
    for (U32 i = 0; i < hdr.msg_iovlen; ++i) {
        totalLen += memory->readd(hdr.msg_iov + 8 * i + 4);
        if (totalLen > 0x7fffffffULL) {
            return -K_EINVAL;
        }
    }
    U32 capacity = (U32)totalLen;
    std::unique_ptr<U8[]> buffer(new (std::nothrow) U8[capacity ? capacity : 1]);
    if (!buffer) {
        return -K_ENOMEM;
    }

    struct sockaddr_in sourceAddress = {};
    U32 guestMessageFlags = 0;
#ifdef WIN32
    int sourceLength = hdr.msg_name ? sizeof(sourceAddress) : 0;
    S32 received = (S32)::recvfrom(this->nativeSocket, (char*)buffer.get(), (int)capacity, nativeFlags,
        hdr.msg_name ? (struct sockaddr*)&sourceAddress : nullptr, hdr.msg_name ? &sourceLength : nullptr);
    if (received < 0) {
        int nativeError = WSAGetLastError();
        if (this->type == K_SOCK_DGRAM && nativeError == WSAEMSGSIZE) {
            received = (S32)capacity;
            guestMessageFlags |= K_MSG_TRUNC;
        }
    }
#else
    struct iovec nativeIov = {};
    struct msghdr nativeMessage = {};
    nativeIov.iov_base = buffer.get();
    nativeIov.iov_len = capacity;
    nativeMessage.msg_name = hdr.msg_name ? &sourceAddress : nullptr;
    nativeMessage.msg_namelen = hdr.msg_name ? sizeof(sourceAddress) : 0;
    nativeMessage.msg_iov = &nativeIov;
    nativeMessage.msg_iovlen = 1;

    S32 received = (S32)::recvmsg(this->nativeSocket, &nativeMessage, nativeFlags);
    socklen_t sourceLength = nativeMessage.msg_namelen;
    guestMessageFlags = (nativeMessage.msg_flags & MSG_TRUNC) ? K_MSG_TRUNC : 0;
#endif
    LOG_SOCK("%x native socket: %x recvmsg flags=%x msg_name=%x msg_namelen=%x result=%x", thread->id,
        nativeSocket, flags, hdr.msg_name, hdr.msg_namelen, received);
    if (received < 0) {
        std::shared_ptr<KNativeSocketObject> t = std::dynamic_pointer_cast<KNativeSocketObject>(shared_from_this());
        U32 result = handleNativeSocketError(t, false);
        if (this->type == K_SOCK_STREAM) {
            memory->writed(address + 4, 0); // msg_namelen, set to 0 for connected sockets
        }
        memory->writed(address + 20, 0); // msg_controllen
        return result;
    }

    U32 copied = 0;
    for (U32 i = 0; i < hdr.msg_iovlen && copied < (U32)received; ++i) {
        U32 guestAddress = memory->readd(hdr.msg_iov + 8 * i);
        U32 guestLength = memory->readd(hdr.msg_iov + 8 * i + 4);
        U32 count = std::min(guestLength, (U32)received - copied);
        memory->memcpy(guestAddress, buffer.get() + copied, count);
        copied += count;
    }
    if (hdr.msg_name && hdr.msg_namelen >= 16) {
        writeSockAddrIn(&sourceAddress, memory, hdr.msg_name);
    }
    memory->writed(address + 4, sourceLength);
    if (this->type == K_SOCK_STREAM) {
        memory->writed(address + 4, 0); // msg_namelen, set to 0 for connected sockets
    }
    memory->writed(address + 20, 0); // msg_controllen
    memory->writed(address + 24, guestMessageFlags);
    if (received > 0 && !(nativeFlags & MSG_PEEK)) {
        recordEth0Rx(received);
    }
    this->error = 0;
    return received;
}

U32 KNativeSocketObject::sendto(KThread* thread, const KFileDescriptorPtr& fd, U32 message, U32 length, U32 flags, U32 dest_addr, U32 dest_len) {
    if (this->nativeSocket < 0) {
        return nativeNetworkUnavailable(this);
    }
    KMemory* memory = thread->memory;
    U32 nativeFlags = 0;
    struct sockaddr_in dest = { 0 };
    int len=sizeof(struct sockaddr_in);
  

    if (flags & K_MSG_OOB) {
        nativeFlags |= MSG_OOB;
        flags &= ~K_MSG_OOB;
    }
    if (flags & K_MSG_NOSIGNAL) {
        flags &= ~K_MSG_NOSIGNAL;
    }
    if (flags) {
        kwarn_fmt("KNativeSocketObject::sendto unsupported flags: %d", flags);
    }
    if (dest_addr) {
        readSockAddrIn(&dest, memory, dest_addr);
    }
    S8* tmp = new S8[length];
    memory->memcpy(tmp, message, length);
    U32 result = (U32)::sendto(this->nativeSocket, (char*)tmp, length, nativeFlags, dest_addr ? (struct sockaddr*)&dest : nullptr, dest_addr ? len : 0);
    LOG_SOCK("%x native socket: %x sendto dest_addr=%x dest_len=%x result=%x", thread->id, nativeSocket, dest_addr, dest_len, result);
    delete[] tmp;
    if ((S32)result>=0) {
        recordEth0Tx(result);
        this->error = 0;
        return result;
    }
    std::shared_ptr< KNativeSocketObject> t = std::dynamic_pointer_cast<KNativeSocketObject>(shared_from_this());
    return handleNativeSocketError(t, true);
}

U32 KNativeSocketObject::recvfrom(KThread* thread, const KFileDescriptorPtr& fd, U32 buffer, U32 length, U32 flags, U32 address, U32 address_len) {
    if (this->nativeSocket < 0) {
        return nativeNetworkUnavailable(this);
    }
    BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(readingCond);
    U32 nativeFlags = 0;
    KMemory* memory = thread->memory;

    if (length && !thread->memory->canWrite(buffer, length)) {
        return -K_EFAULT;
    }
    if (flags & K_MSG_OOB)
        nativeFlags|=MSG_OOB;
    if (flags & K_MSG_PEEK)
        nativeFlags|=MSG_PEEK;
    if (flags & (~3)) {
        kwarn_fmt("krecvfrom unsupported flags: %d", flags);
    }
    int inLen=0;
    socklen_t outLen=0;
    struct sockaddr_in addr = {0};

    if (address_len) {
        inLen = sizeof(struct sockaddr_in);
        readSockAddrIn(&addr, memory, address);
    }
    char* tmp = nullptr;
    
    if (length) {
        tmp = new char[length];
    }
    outLen = inLen;
    U32 result = (U32)::recvfrom(this->nativeSocket, tmp, length, nativeFlags, address_len?(struct sockaddr*)&addr:nullptr, address_len?&outLen: nullptr);
    LOG_SOCK("%x native socket: %x recvfrom buffer=%x length=%d address=%x address_len=%x flags=%x result=%x", thread->id, nativeSocket, buffer, length, address, address_len, flags, result);
    if ((S32)result>=0) {
        if (!(nativeFlags & MSG_PEEK)) {
            recordEth0Rx(result);
        }
        memory->memcpy(buffer, tmp, result);
        if (address) {
            writeSockAddrIn(&addr, memory, address);
        }
        if (address_len) {
            memory->writed(address_len, 16);
        }
        this->error = 0;
    } else {
        std::shared_ptr< KNativeSocketObject> t = std::dynamic_pointer_cast<KNativeSocketObject>(shared_from_this());
        result = handleNativeSocketError(t, false);
        if ((S32)result == -K_EMSGSIZE) {
            if (length && buffer) {
                memory->memcpy(buffer, tmp, length);
            }
            if (address) {
                writeSockAddrIn(&addr, memory, address);
            }
            if (address_len) {
                memory->writed(address_len, 16);
            }
        } 
    }
    if (tmp) {
        delete[] tmp;
    }
    return result;
}

FsOpenNode* openHosts(const std::shared_ptr<FsNode>& node, U32 flags, U32 data) {
#ifdef WIN32
    if (!winsock_intialized) {
        WSADATA wsaData;
        static_cast<void>(WSAStartup(0x0202, &wsaData));
        winsock_intialized = 1;
    }
#endif
    char name[256] = {};
    char buf[256] = {};
    name[0] = 0;
    if (gethostname(name, 256) != 0) {
        strcpy(name, "Boxedwine");
    }
    snprintf(buf, sizeof(buf), "127.0.0.1\tlocalhost\n127.0.1.1\t%s\n::1\tip6-localhost ip6-loopback", name);
    return new BufferAccess(node, flags, BString::copy(buf));
}

FsOpenNode* openHostname(const std::shared_ptr<FsNode>& node, U32 flags, U32 data) {
#ifdef WIN32
    if (!winsock_intialized) {
        WSADATA wsaData;
        static_cast<void>(WSAStartup(0x0202, &wsaData));
        winsock_intialized = 1;
    }
#endif
    char buf[256];
    buf[0] = 0;
    if (gethostname(buf, 256) != 0) {
        strcpy(buf, "Boxedwine");
    }
    return new BufferAccess(node, flags, BString::copy(buf));
}

U32 ipAddress() {
#ifdef __EMSCRIPTEN__
    return 0;
#else
    char hostbuffer[256];
    struct hostent* host_entry;
    int hostname;
    struct in_addr* addr_list;

    // retrieve hostname
    hostname = gethostname(hostbuffer, sizeof(hostbuffer));
    if (hostname == -1) {
        return 0;
    }

    // Retrieve IP addresses
    host_entry = gethostbyname(hostbuffer);
    if (host_entry == NULL) {
        return 0;
    }
    addr_list = *(struct in_addr**)host_entry->h_addr_list;
#ifdef WIN32
    return addr_list->S_un.S_addr;
#else
    return addr_list->s_addr;
#endif
#endif
}
