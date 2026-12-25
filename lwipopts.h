// Settings for lwIP (the network stack) in the subtitle box (more TCP connections).
// Polling mode without an operating system: all networking is handled by core 1.
#ifndef _LWIPOPTS_H
#define _LWIPOPTS_H

#define NO_SYS                      1
#define LWIP_SOCKET                 0
#define LWIP_NETCONN                0
#define MEM_LIBC_MALLOC             0
#define MEM_ALIGNMENT               4
#define MEM_SIZE                    24000   // measured highest use 15 484 during SRT downloads. Taken from
                                            // the system heap (lowest free about 25 kB).
#define MEMP_NUM_TCP_SEG            32
#define MEMP_NUM_TCP_PCB            12      // The web page polls the box every second
#define MEMP_NUM_ARP_QUEUE          10
#define PBUF_POOL_SIZE              8       // measured highest use 1.
                                            // 8 is also the lowest that TCP_WND (8 * TCP_MSS) allows.
#define IP_REASS_MAX_PBUFS          4       // lwIP requires the pool to be larger than this (default 10),
#define MEMP_NUM_REASSDATA          2       // so that fragmented packets can never take every pool buffer
#define LWIP_ARP                    1
#define LWIP_ETHERNET               1
#define LWIP_ICMP                   1
#define LWIP_RAW                    1
#define TCP_MSS                     1460
#define TCP_WND                     (8 * TCP_MSS)
#define TCP_SND_BUF                 (8 * TCP_MSS)
#define TCP_SND_QUEUELEN            ((4 * (TCP_SND_BUF) + (TCP_MSS - 1)) / (TCP_MSS))
#define LWIP_NETIF_STATUS_CALLBACK  1
#define LWIP_NETIF_LINK_CALLBACK    1
#define LWIP_NETIF_HOSTNAME         1
#define LWIP_NETIF_TX_SINGLE_PBUF   1
#define LWIP_CHKSUM_ALGORITHM       3
#define LWIP_DHCP                   1
#define LWIP_IPV4                   1
#define LWIP_TCP                    1
#define LWIP_UDP                    1
#define LWIP_DNS                    1
#define MEMP_NUM_UDP_PCB            6       // DHCP client, DNS client, and the phone setup network's DHCP and DNS
                                            // servers (default 4, which would leave none spare)
#define LWIP_TCP_KEEPALIVE          1
#define DHCP_DOES_ARP_CHECK         0
#define LWIP_DHCP_DOES_ACD_CHECK    0
//  statistics for lwIP's memory only (its heap and pools), to measure the
// highest use. All other statistics stay off.
#define LWIP_STATS                  1
#define MEM_STATS                   1
#define MEMP_STATS                  1
#define SYS_STATS                   0
#define LINK_STATS                  0
#define ETHARP_STATS                0
#define IP_STATS                    0
#define IPFRAG_STATS                0
#define ICMP_STATS                  0
#define IGMP_STATS                  0
#define UDP_STATS                   0
#define TCP_STATS                   0

#endif
