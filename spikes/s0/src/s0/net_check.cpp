// ENet check: a server host on 127.0.0.1 (OS-assigned port), a client connects, sends
// "s0-ping" reliably, the server answers "s0-pong". Fails on timeout or wrong payload.
#include "s0.hpp"

#include <enet/enet.h>

#include <cstdio>
#include <cstring>

namespace s0 {

namespace {

bool payloadIs(const ENetPacket* p, const char* text) {
    const size_t n = std::strlen(text) + 1;
    return p->dataLength == n && std::memcmp(p->data, text, n) == 0;
}

void sendText(ENetPeer* peer, const char* text) {
    ENetPacket* p = enet_packet_create(text, std::strlen(text) + 1, ENET_PACKET_FLAG_RELIABLE);
    enet_peer_send(peer, 0, p);
}

}  // namespace

int runNetCheck() {
    if (enet_initialize() != 0) {
        std::printf("net: FAIL enet_initialize\n");
        return 1;
    }
    int result = 1;
    ENetAddress bindAddr{};
    enet_address_set_host_ip(&bindAddr, "127.0.0.1");
    bindAddr.port = 0;
    ENetHost* server = enet_host_create(&bindAddr, 4, 2, 0, 0);
    ENetHost* client = enet_host_create(nullptr, 1, 2, 0, 0);
    ENetAddress bound{};
    if (!server || !client || enet_socket_get_address(server->socket, &bound) != 0 || bound.port == 0) {
        std::printf("net: FAIL host creation / bound address\n");
    } else {
        ENetAddress target{};
        enet_address_set_host_ip(&target, "127.0.0.1");
        target.port = bound.port;
        ENetPeer* peer = enet_host_connect(client, &target, 2, 0);
        bool serverConnected = false, clientConnected = false, pingSeen = false, pongSeen = false, bad = false;
        const enet_uint32 start = enet_time_get();
        while (!pongSeen && !bad && enet_time_get() - start < 5000) {
            ENetEvent ev;
            while (enet_host_service(server, &ev, 5) > 0) {
                if (ev.type == ENET_EVENT_TYPE_CONNECT) serverConnected = true;
                if (ev.type == ENET_EVENT_TYPE_RECEIVE) {
                    if (payloadIs(ev.packet, "s0-ping")) {
                        pingSeen = true;
                        sendText(ev.peer, "s0-pong");
                    } else {
                        bad = true;
                    }
                    enet_packet_destroy(ev.packet);
                }
            }
            while (enet_host_service(client, &ev, 5) > 0) {
                if (ev.type == ENET_EVENT_TYPE_CONNECT) {
                    clientConnected = true;
                    sendText(peer, "s0-ping");
                }
                if (ev.type == ENET_EVENT_TYPE_RECEIVE) {
                    if (payloadIs(ev.packet, "s0-pong")) pongSeen = true;
                    else bad = true;
                    enet_packet_destroy(ev.packet);
                }
            }
        }
        const enet_uint32 elapsed = enet_time_get() - start;
        std::printf("net: enet %u.%u.%u port=%u server_connect=%d client_connect=%d ping=%d pong=%d bad=%d ms=%u\n",
                    ENET_VERSION_MAJOR, ENET_VERSION_MINOR, ENET_VERSION_PATCH, unsigned(bound.port),
                    serverConnected, clientConnected, pingSeen, pongSeen, bad, unsigned(elapsed));
        if (serverConnected && clientConnected && pingSeen && pongSeen && !bad) {
            std::printf("net: OK\n");
            result = 0;
        } else {
            std::printf("net: FAIL exchange incomplete\n");
        }
        enet_peer_disconnect_now(peer, 0);
    }
    if (client) enet_host_destroy(client);
    if (server) enet_host_destroy(server);
    enet_deinitialize();
    return result;
}

}  // namespace s0
