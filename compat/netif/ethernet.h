// Tiny stand-in for lwIP's <netif/ethernet.h>.
// Only needed when building with -DUSE_ECM=1 (TinyUSB's rndis_reports.c includes it
// just for SIZEOF_ETH_HDR). lwIP itself is NOT used in this project.
#ifndef COMPAT_NETIF_ETHERNET_H
#define COMPAT_NETIF_ETHERNET_H
#define SIZEOF_ETH_HDR 14
#endif
