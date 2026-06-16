#ifndef NET_H
#define NET_H

#include <stdbool.h>
#include <stdint.h>
#include <netinet/in.h>

#define NET_MAGIC   0x4B423258  /* 'KB2X' */
#define NET_VERSION 1
#define NET_DEFAULT_PORT 7373

typedef enum {
        NET_TYPE_KEY   = 0,
        NET_TYPE_HELLO = 1,
        NET_TYPE_BYE   = 2,
} Net_Packet_Type;

/*
 * Wire format: 12 bytes, packed
 *
 *   0       4       5       6       8       12
 *   +-------+-------+-------+-------+-------+
 *   | magic | ver   | type  | code  | value |
 *   +-------+-------+-------+-------+-------+
 *   uint32  uint8   uint8   uint16  int32
 *
 * All multi-byte fields are big-endian on the wire.
 */
#define NET_PACKET_SIZE 12

typedef struct {
        uint32_t magic;
        uint8_t  version;
        uint8_t  type;
        uint16_t code;
        int32_t  value;
} Net_Packet;

/*
 * Client slot tracked by the server.
 * UDP has no real connections, so we track unique source
 * addresses and expire them after NET_CLIENT_TIMEOUT_SEC
 * of inactivity.
 */
#define NET_CLIENT_TIMEOUT_SEC 20

typedef struct {
        struct sockaddr_in addr;
        time_t last_seen;
        bool occupied;
} Net_Client_Slot;

/* ---- sender (client) ---- */

typedef struct {
        int fd;
        struct sockaddr_in dest;
} Net_Sender;

bool net_sender_open(Net_Sender *s, const char *host, uint16_t port);
void net_sender_close(Net_Sender *s);
bool net_sender_send(Net_Sender *s, Net_Packet_Type type, uint16_t code, int32_t value);

/* ---- receiver (server) ---- */

typedef struct {
        int fd;
        uint16_t port;
} Net_Receiver;

bool net_receiver_open(Net_Receiver *r, uint16_t port);
void net_receiver_close(Net_Receiver *r);

/*
 * Block until a valid packet arrives.
 * Fills out `pkt` and `src`.
 * Returns false on unrecoverable error.
 * Invalid/unknown packets are silently dropped (returns true, pkt.type == -1).
 */
bool net_receiver_recv(Net_Receiver *r, Net_Packet *pkt, struct sockaddr_in *src);

/* ---- shared helpers ---- */

void        net_packet_encode(const Net_Packet *pkt, uint8_t buf[NET_PACKET_SIZE]);
bool        net_packet_decode(const uint8_t buf[NET_PACKET_SIZE], Net_Packet *pkt);
const char *net_addr_str(const struct sockaddr_in *addr);     /* static buffer */

#endif /* NET_H */

#ifdef NET_IMPLEMENTATION

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* ---- encoding ---- */

void net_packet_encode(const Net_Packet *pkt, uint8_t buf[NET_PACKET_SIZE]) {
        buf[0]  = (pkt->magic >> 24) & 0xFF;
        buf[1]  = (pkt->magic >> 16) & 0xFF;
        buf[2]  = (pkt->magic >>  8) & 0xFF;
        buf[3]  = (pkt->magic      ) & 0xFF;
        buf[4]  = pkt->version;
        buf[5]  = pkt->type;
        buf[6]  = (pkt->code >> 8) & 0xFF;
        buf[7]  = (pkt->code     ) & 0xFF;
        buf[8]  = ((uint32_t)pkt->value >> 24) & 0xFF;
        buf[9]  = ((uint32_t)pkt->value >> 16) & 0xFF;
        buf[10] = ((uint32_t)pkt->value >>  8) & 0xFF;
        buf[11] = ((uint32_t)pkt->value      ) & 0xFF;
}

bool net_packet_decode(const uint8_t buf[NET_PACKET_SIZE], Net_Packet *pkt) {
        pkt->magic =
                ((uint32_t)buf[0] << 24) |
                ((uint32_t)buf[1] << 16) |
                ((uint32_t)buf[2] <<  8) |
                ((uint32_t)buf[3]);

        if (pkt->magic != NET_MAGIC)
                return false;

        pkt->version = buf[4];

        if (pkt->version != NET_VERSION)
                return false;

        pkt->type = buf[5];
        pkt->code = ((uint16_t)buf[6] << 8) | buf[7];
        pkt->value = (int32_t)(
                        ((uint32_t)buf[8]  << 24) |
                        ((uint32_t)buf[9]  << 16) |
                        ((uint32_t)buf[10] <<  8) |
                        ((uint32_t)buf[11]));

        return true;
}

const char *net_addr_str(const struct sockaddr_in *addr) {
        static char buf[INET_ADDRSTRLEN + 8];
        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &addr->sin_addr, ip, sizeof(ip));
        snprintf(buf, sizeof(buf), "%s:%u", ip, ntohs(addr->sin_port));
        return buf;
}

/* ---- sender ---- */

bool net_sender_open(Net_Sender *s, const char *host, uint16_t port) {
        memset(s, 0, sizeof(*s));

        s->fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (s->fd < 0)
                return false;

        struct addrinfo hints = {0};
        hints.ai_family   = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;

        struct addrinfo *res = NULL;

        char port_str[8];
        snprintf(port_str, sizeof(port_str), "%u", port);

        if (getaddrinfo(host, port_str, &hints, &res) != 0 || res == NULL) {
                close(s->fd);
                s->fd = -1;
                return false;
        }

        memcpy(&s->dest,
                        res->ai_addr,
                        sizeof(s->dest));

        freeaddrinfo(res);

        return true;
}

void net_sender_close(Net_Sender *s) {
        if (s->fd >= 0) {
                close(s->fd);
                s->fd = -1;
        }
}

bool net_sender_send(Net_Sender *s, Net_Packet_Type type, uint16_t code, int32_t value) {
        Net_Packet pkt = {
                .magic   = NET_MAGIC,
                .version = NET_VERSION,
                .type    = (uint8_t)type,
                .code    = code,
                .value   = value,
        };

        uint8_t buf[NET_PACKET_SIZE];
        net_packet_encode(&pkt, buf);

        ssize_t sent = sendto(
                        s->fd,
                        buf,
                        NET_PACKET_SIZE,
                        0,
                        (struct sockaddr *)&s->dest,
                        sizeof(s->dest));

        return sent == NET_PACKET_SIZE;
}

/* ---- receiver ---- */

bool net_receiver_open(Net_Receiver *r, uint16_t port) {
        memset(r, 0, sizeof(*r));

        r->fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (r->fd < 0)
                return false;

        int reuse = 1;
        setsockopt(r->fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

        struct sockaddr_in addr = {0};
        addr.sin_family      = AF_INET;
        addr.sin_port        = htons(port);
        addr.sin_addr.s_addr = INADDR_ANY;

        if (bind(r->fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
                close(r->fd);
                r->fd = -1;
                return false;
        }

        r->port = port;

        return true;
}

void net_receiver_close(Net_Receiver *r) {
        if (r->fd >= 0) {
                close(r->fd);
                r->fd = -1;
        }
}

bool net_receiver_recv(Net_Receiver *r, Net_Packet *pkt, struct sockaddr_in *src) {
        uint8_t buf[NET_PACKET_SIZE];

        socklen_t src_len = sizeof(*src);

        ssize_t n = recvfrom(
                        r->fd,
                        buf,
                        sizeof(buf),
                        0,
                        (struct sockaddr *)src,
                        &src_len);

        if (n < 0)
                return false;

        if (n != NET_PACKET_SIZE) {
                pkt->type = (uint8_t)-1;
                return true;
        }

        if (!net_packet_decode(buf, pkt)) {
                pkt->type = (uint8_t)-1;
                return true;
        }

        return true;
}

#endif /* NET_IMPLEMENTATION */
