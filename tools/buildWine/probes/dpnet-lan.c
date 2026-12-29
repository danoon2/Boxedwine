/* Exercise the Wine dpnet LAN transport with two independently initialized peers. */
#define COBJMACROS
#include <winsock2.h>
#include <windows.h>
#include <objbase.h>
#include <dplay8.h>
#include <stdio.h>

#define check(expr) do { if (!(expr)) { printf("FAILED line %u: %s\n", __LINE__, #expr); ExitProcess(1); } } while (0)
#define ok(expr) do { HRESULT result_ = (expr); if (FAILED(result_)) { \
    printf("FAILED line %u: %s returned %#lx\n", __LINE__, #expr, result_); ExitProcess(1); } } while (0)

struct endpoint
{
    IDirectPlay8Peer *peer;
    IDirectPlay8Address *found;
    HANDLE received, joined, connected, discovery, left, terminated;
    DWORD self, remote, created, destroyed, returned;
    DPNHANDLE buffer;
    BYTE *data;
    HRESULT result;
};

static const GUID app = {0x62a5f26a, 0x9421, 0x4dbc, {0xb8,0x27,0x0b,0x7e,0x10,0x86,0xa3,0xd5}};
static DWORD port = 32987;
static WCHAR session[] = L"Test session";
static char query[] = "hello", response[] = "found", payload[] = "packet";
static BYTE broadcast_data[983];
static BOOL broadcast_test;

static HRESULT WINAPI on_message(void *context, DWORD id, void *data)
{
    struct endpoint *ep = context;
    switch (id)
    {
    case DPN_MSGID_CREATE_PLAYER:
    {
        DPNMSG_CREATE_PLAYER *m = data;
        DPN_PLAYER_INFO *info;
        DWORD size = 0;
        check(IDirectPlay8Peer_GetPeerInfo(ep->peer, m->dpnidPlayer, NULL, &size, 0) == DPNERR_BUFFERTOOSMALL);
        check(size >= sizeof(*info));
        info = calloc(1, size);
        info->dwSize = sizeof(*info);
        ok(IDirectPlay8Peer_GetPeerInfo(ep->peer, m->dpnidPlayer, info, &size, 0));
        check(info->pwszName && !wcscmp(info->pwszName, (info->dwPlayerFlags & DPNPLAYER_HOST) ? L"Host" : L"Guest"));
        if (info->dwPlayerFlags & DPNPLAYER_LOCAL)
        {
            check(m->pvPlayerContext == ep);
            ep->self = m->dpnidPlayer;
        }
        else ep->remote = m->dpnidPlayer;
        m->pvPlayerContext = ep;
        ep->created++;
        free(info);
        if (ep->created == 2) SetEvent(ep->joined);
        break;
    }
    case DPN_MSGID_TERMINATE_SESSION:
    {
        DPNMSG_TERMINATE_SESSION *m = data;
        check(m->hResultCode == DPNERR_HOSTTERMINATEDSESSION);
        check(m->dwTerminateDataSize == sizeof(payload) && !memcmp(m->pvTerminateData, payload, sizeof(payload)));
        SetEvent(ep->terminated);
        break;
    }
    case DPN_MSGID_DESTROY_PLAYER:
        ep->destroyed++;
        SetEvent(ep->left);
        break;
    case DPN_MSGID_ENUM_HOSTS_QUERY:
    {
        DPNMSG_ENUM_HOSTS_QUERY *m = data;
        if (broadcast_test)
        {
            check(m->dwReceivedDataSize == sizeof(broadcast_data));
            check(!memcmp(m->pvReceivedData, broadcast_data, sizeof(broadcast_data)));
        }
        else check(m->dwReceivedDataSize == sizeof(query) && !memcmp(m->pvReceivedData, query, sizeof(query)));
        m->pvResponseData = response;
        m->dwResponseDataSize = sizeof(response);
        break;
    }
    case DPN_MSGID_RETURN_BUFFER:
        ep->returned++;
        if (broadcast_test) SetEvent(ep->discovery);
        break;
    case DPN_MSGID_ENUM_HOSTS_RESPONSE:
    {
        DPNMSG_ENUM_HOSTS_RESPONSE *m = data;
        check(m->dwResponseDataSize == sizeof(response) && !memcmp(m->pvResponseData, response, sizeof(response)));
        check(!wcscmp(m->pApplicationDescription->pwszSessionName, session));
        check(m->pApplicationDescription->dwCurrentPlayers == 1);
        if (!ep->found)
        {
            IDirectPlay8AddressIP *ip;
            WCHAR name[32];
            DWORD length = 32;
            USHORT found_port;
            ok(IDirectPlay8Address_Duplicate(m->pAddressSender, &ep->found));
            check(IDirectPlay8Address_IsEqual(ep->found, m->pAddressSender) == DPNSUCCESS_EQUAL);
            ok(IDirectPlay8Address_QueryInterface(ep->found, &IID_IDirectPlay8AddressIP, (void **)&ip));
            ok(ip->lpVtbl->GetAddress(ip, name, &length, &found_port));
            check(found_port == port);
            if (broadcast_test) wprintf(L"Found host %ls\n", name);
            else check(!wcscmp(name, L"127.0.0.1"));
            ip->lpVtbl->Release(ip);
        }
        SetEvent(ep->discovery);
        break;
    }
    case DPN_MSGID_INDICATE_CONNECT:
    {
        DPNMSG_INDICATE_CONNECT *m = data;
        if (m->dwUserConnectDataSize != sizeof(query) || memcmp(m->pvUserConnectData, query, sizeof(query)))
            return E_FAIL;
        m->pvReplyData = response;
        m->dwReplyDataSize = sizeof(response);
        break;
    }
    case DPN_MSGID_CONNECT_COMPLETE:
    {
        DPNMSG_CONNECT_COMPLETE *m = data;
        ep->result = m->hResultCode;
        if (SUCCEEDED(ep->result))
            check(m->dwApplicationReplyDataSize == sizeof(response) && !memcmp(m->pvApplicationReplyData, response, sizeof(response)));
        SetEvent(ep->connected);
        break;
    }
    case DPN_MSGID_RECEIVE:
    {
        DPNMSG_RECEIVE *m = data;
        check(m->dpnidSender == ep->remote && m->pvPlayerContext == ep);
        check(m->dwReceiveDataSize == sizeof(payload));
        ep->buffer = m->hBufferHandle;
        ep->data = m->pReceiveData;
        SetEvent(ep->received);
        return DPNSUCCESS_PENDING;
    }
    }
    return DPN_OK;
}

static void init(struct endpoint *ep, WCHAR *name)
{
    DPN_PLAYER_INFO info = {sizeof(info), DPNINFO_NAME, name};
    ep->received = CreateEventW(NULL, FALSE, FALSE, NULL);
    ep->joined = CreateEventW(NULL, FALSE, FALSE, NULL);
    ep->connected = CreateEventW(NULL, FALSE, FALSE, NULL);
    ep->discovery = CreateEventW(NULL, FALSE, FALSE, NULL);
    ep->terminated = CreateEventW(NULL, FALSE, FALSE, NULL);
    ep->left = CreateEventW(NULL, FALSE, FALSE, NULL);
    ok(CoCreateInstance(&CLSID_DirectPlay8Peer, NULL, CLSCTX_INPROC_SERVER, &IID_IDirectPlay8Peer, (void **)&ep->peer));
    ok(IDirectPlay8Peer_Initialize(ep->peer, ep, on_message, 0));
    ok(IDirectPlay8Peer_SetPeerInfo(ep->peer, &info, NULL, NULL, DPNSETPEERINFO_SYNC));
}

static void finish(struct endpoint *ep)
{
    ok(IDirectPlay8Peer_Close(ep->peer, 0));
    check(ep->created == ep->destroyed);
    IDirectPlay8Peer_Release(ep->peer);
    if (ep->found) IDirectPlay8Address_Release(ep->found);
    CloseHandle(ep->received);
    CloseHandle(ep->joined);
    CloseHandle(ep->connected);
    CloseHandle(ep->discovery);
    CloseHandle(ep->left);
    CloseHandle(ep->terminated);
}


static void exchange(struct endpoint *from, struct endpoint *to, DPNID recipient)
{
    DPN_BUFFER_DESC parts[] = {{2, (BYTE *)payload}, {sizeof(payload)-2, (BYTE *)payload+2}};
    ok(IDirectPlay8Peer_SendTo(from->peer, recipient, parts, 2, 0, NULL, NULL,
            DPNSEND_SYNC | DPNSEND_GUARANTEED | DPNSEND_NOLOOPBACK));
    check(WaitForSingleObject(to->received, 5000) == WAIT_OBJECT_0);
    check(!memcmp(to->data, payload, sizeof(payload)));
    ok(IDirectPlay8Peer_ReturnBuffer(to->peer, to->buffer, 0));
    check(IDirectPlay8Peer_ReturnBuffer(to->peer, to->buffer, 0) == DPNERR_INVALIDHANDLE);
}

int main(int argc, char **argv)
{
    struct endpoint host = {0}, guest = {0};
    IDirectPlay8Address *address;
    DPN_APPLICATION_DESC desc = {sizeof(desc)};
    DPNHANDLE handle;
    WCHAR loopback[] = L"127.0.0.1";
    DPNID ids[2];
    DWORD count = 2;
    DWORD size = 0;
    DPN_APPLICATION_DESC *copy;
    void *context;

    if (argc > 1 && !freopen(argv[1], "w", stdout)) return 2;
    setbuf(stdout, NULL);
    ok(CoInitialize(NULL));
    ok(CoCreateInstance(&CLSID_DirectPlay8Address, NULL, CLSCTX_INPROC_SERVER,
            &IID_IDirectPlay8Address, (void **)&address));
    ok(IDirectPlay8Address_SetSP(address, &CLSID_DP8SP_TCPIP));
    ok(IDirectPlay8Address_AddComponent(address, DPNA_KEY_PORT, &port, sizeof(port), DPNA_DATATYPE_DWORD));
    desc.guidApplication = app;
    desc.dwMaxPlayers = 2;
    desc.pwszSessionName = session;
    if (argc > 2)
    {
        unsigned int i;
        broadcast_test = TRUE;
        for (i = 0; i < sizeof(broadcast_data); ++i) broadcast_data[i] = (BYTE)i;
        if (!strcmp(argv[2], "host"))
        {
            init(&host, L"Host");
            ok(IDirectPlay8Peer_Host(host.peer, &desc, &address, 1, NULL, NULL, &host, 0));
            puts("waiting for broadcast");
            check(WaitForSingleObject(host.discovery, 60000) == WAIT_OBJECT_0);
            finish(&host);
        }
        else
        {
            check(!strcmp(argv[2], "broadcast"));
            init(&guest, L"Guest");
            check(IDirectPlay8Peer_EnumHosts(guest.peer, &desc, address, NULL, broadcast_data,
                    sizeof(broadcast_data), 5, 1000, 1000, NULL, &handle, 0) == DPNSUCCESS_PENDING);
            check(WaitForSingleObject(guest.discovery, 6000) == WAIT_OBJECT_0);
            finish(&guest);
        }
        IDirectPlay8Address_Release(address);
        CoUninitialize();
        puts("PASS");
        return 0;
    }
    init(&host, L"Host");
    init(&guest, L"Guest");
    ok(IDirectPlay8Peer_Host(host.peer, &desc, &address, 1, NULL, NULL, &host, 0));
    check(host.self && host.created == 1);
    check(IDirectPlay8Peer_GetApplicationDesc(host.peer, NULL, &size, 0) == DPNERR_BUFFERTOOSMALL);
    check(size >= sizeof(desc));
    copy = calloc(1, size);
    copy->dwSize = sizeof(*copy);
    ok(IDirectPlay8Peer_GetApplicationDesc(host.peer, copy, &size, 0));
    check(copy->dwCurrentPlayers == 1 && !wcscmp(copy->pwszSessionName, session));
    check(IsEqualGUID(&app, &copy->guidApplication));
    free(copy);
    ok(IDirectPlay8Peer_GetPlayerContext(host.peer, host.self, &context, 0));
    check(context == &host);
    puts("host created");
    ok(IDirectPlay8Address_AddComponent(address, DPNA_KEY_HOSTNAME, loopback, sizeof(loopback), DPNA_DATATYPE_STRING));
    check(IDirectPlay8Peer_EnumHosts(guest.peer, &desc, address, NULL, query, sizeof(query),
            3, 500, 500, NULL, &handle, 0) == DPNSUCCESS_PENDING);
    check(WaitForSingleObject(guest.discovery, 5000) == WAIT_OBJECT_0);
    ok(IDirectPlay8Peer_CancelAsyncOperation(guest.peer, handle, 0));
    puts("discovery passed");
    check(IDirectPlay8Peer_Connect(guest.peer, &desc, guest.found, NULL, NULL, NULL, NULL, 0,
            &guest, NULL, NULL, DPNCONNECT_SYNC) == DPNERR_HOSTREJECTEDCONNECTION);
    check(host.created == 1 && guest.created == 0);
    ResetEvent(guest.connected);
    puts("rejection passed");
    check(IDirectPlay8Peer_Connect(guest.peer, &desc, guest.found, NULL, NULL, NULL, query, sizeof(query),
            &guest, NULL, &handle, 0) == DPNSUCCESS_PENDING);
    check(WaitForSingleObject(guest.connected, 15000) == WAIT_OBJECT_0);
    ok(guest.result);
    check(WaitForSingleObject(host.joined, 5000) == WAIT_OBJECT_0);
    check(WaitForSingleObject(guest.joined, 5000) == WAIT_OBJECT_0);
    check(host.self == guest.remote && host.remote == guest.self);
    ok(IDirectPlay8Peer_EnumPlayersAndGroups(host.peer, ids, &count, DPNENUM_PLAYERS));
    check(count == 2 && host.returned >= 2);
    puts("join passed");
    exchange(&host, &guest, guest.self);
    exchange(&guest, &host, DPNID_ALL_PLAYERS_GROUP);
    puts("bidirectional data passed");
    finish(&guest);
    check(WaitForSingleObject(host.left, 5000) == WAIT_OBJECT_0);
    memset(&guest, 0, sizeof(guest));
    init(&guest, L"Guest");
    ok(IDirectPlay8Peer_Connect(guest.peer, &desc, address, NULL, NULL, NULL, query, sizeof(query),
            &guest, NULL, NULL, DPNCONNECT_SYNC));
    check(WaitForSingleObject(guest.joined, 5000) == WAIT_OBJECT_0);
    ok(IDirectPlay8Peer_DestroyPeer(host.peer, guest.self, payload, sizeof(payload), 0));
    check(WaitForSingleObject(guest.terminated, 5000) == WAIT_OBJECT_0);
    check(WaitForSingleObject(host.left, 5000) == WAIT_OBJECT_0);
    finish(&guest);
    puts("rejoin and removal passed");
    finish(&host);
    IDirectPlay8Address_Release(address);
    CoUninitialize();
    puts("PASS");
    return 0;
}
