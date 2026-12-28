# DirectPlay 8 peer sessions on a LAN

The Wine 11.0 builder applies [the LAN patch](../patches/wine11_dpnet_lan.patch)
after [the startup patch](dpnet-startup.md). Both filesystem variants build
the same Wine module. The transport requires working Winsock TCP listeners,
UDP datagrams and a route between peers. The browser still needs a configured
network gateway. Validation here covers the Win64 engine.

Use matching patched builds on a trusted IPv4 LAN. This is a private wire
protocol. It cannot join Microsoft DirectPlay sessions. Traffic is unencrypted.
The implementation rejects password-protected and signed sessions. It has no
matchmaking service, NAT traversal, host migration, group management or
separate DirectPlay client/server support.

## Transport

* The host binds a TCP listener and a UDP discovery socket on the requested
  port (6073 by default, 34987 for Rise of Nations Gold). Directed and
  broadcast queries match the application and optional session GUIDs.
* The host accepts or rejects joins through the application's callback,
  assigns player IDs and relays messages. All payloads use ordered TCP,
  including sends for which the caller did not request guaranteed delivery.
  Send completion means the payload was copied into the local queue.
* The protocol supports up to 16 players, 255 UTF-16 code units per name,
  4096 bytes each for player and application data and 1 MiB per message.
  Each peer supports one active enumeration and one session.
* The worker serializes network events. Callbacks can query peer state
  and return retained buffers. Closing the peer stops the worker and
  releases its sockets. The host leaving ends the session.

## Regression checks

Build the two probes with MinGW and run them inside a fresh Boxedwine root
with the candidate filesystem. The LAN probe opens port 32987 for its test.
The optional first argument is a writable guest path for the result file.

```sh
i686-w64-mingw32-gcc -O2 -Wall -Werror dpnet-lan.c -o lan.exe -lole32 -ldxguid
i686-w64-mingw32-gcc -O2 dpnet-startup.c -o startup.exe -lole32 -ldxguid
```

For a local test with a module overlay, specify the overlay first and the
full Wine filesystem second. The first ZIP takes precedence for duplicate
paths. The overlay should contain only
`opt/wine/lib/wine/i386-unix/dpnet.dll.so`.

Require the final `PASS` from `lan.exe` and compare all 40 startup lines
with [the Windows reference](dpnet-startup.windows.txt). The LAN probe
uses two independent DirectPlay peers. It checks local player callbacks,
session descriptions, discovery and address duplication, rejection, joining,
unicast and broadcast, retained buffers, disconnect, rejoining and removal.

For the game check, launch two isolated Rise of Nations Gold installations.
Select Multiplayer Game and Local Area Network or Direct Internet. Click
Create on one copy and join its advertised game on the other. Verify that
both see the same players, that checking Ready updates the other copy,
and that the host can start the game. Use different profile names if
saving is required. No Microsoft DirectPlay DLLs or game changes are needed.
