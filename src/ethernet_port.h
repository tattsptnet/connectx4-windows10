#ifndef CONNECTX4_ETHERNET_PORT_H
#define CONNECTX4_ETHERNET_PORT_H

#include "hca.h"

typedef struct ConnectX4EthernetPort {
    uint8_t mac[6];
    uint8_t min_inline_mode;
    uint16_t mtu;
} ConnectX4EthernetPort;

typedef struct ConnectX4EthernetLink {
    uint64_t bits_per_second;
    int up;
} ConnectX4EthernetLink;

ConnectX4HcaStatus ConnectX4ReadEthernetPort(ConnectX4Hca *hca,
                                             ConnectX4EthernetPort *port);
ConnectX4HcaStatus ConnectX4SetEthernetAdmin(ConnectX4Hca *hca, int up);
ConnectX4HcaStatus ConnectX4ReadEthernetLink(ConnectX4Hca *hca,
                                             ConnectX4EthernetLink *link);

#endif
