/* SPDX-License-Identifier: GPL-3.0-or-later */
/* lwIP configuration for the single-threaded WireGuard tunnel. */
#ifndef LWIPOPTS_H
#define LWIPOPTS_H

#define NO_SYS                      1
#define LWIP_SOCKET                 0
#define LWIP_NETCONN                0
#define LWIP_NETIF_API              0
#define SYS_LIGHTWEIGHT_PROT        0
/* The PSP is 32-bit, but the host test build is 64-bit and its pointer-sized
 * memp links need 8-byte alignment (UBSan flags the 4-byte pool). */
#if defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ >= 8
#define MEM_ALIGNMENT               8
#else
#define MEM_ALIGNMENT               4
#endif

#define MEM_LIBC_MALLOC             0
#define MEMP_MEM_MALLOC             0
#define MEM_SIZE                    (128 * 1024)
#define MEMP_NUM_PBUF               32
#define MEMP_NUM_UDP_PCB            2
#define MEMP_NUM_TCP_PCB            6
#define MEMP_NUM_TCP_PCB_LISTEN     1
#define MEMP_NUM_TCP_SEG            64
#define MEMP_NUM_SYS_TIMEOUT        8
#define PBUF_POOL_SIZE              96
#define PBUF_POOL_BUFSIZE           1500

#define LWIP_IPV4                   1
#define LWIP_IPV6                   0
#define LWIP_ARP                    0
#define LWIP_ETHERNET               0
#define LWIP_RAW                    0
#define LWIP_DHCP                   0
#define LWIP_AUTOIP                 0
#define LWIP_IGMP                   0
#define LWIP_ICMP                   1
#define LWIP_DNS                    1
#define LWIP_UDP                    1
#define LWIP_TCP                    1
#define LWIP_SINGLE_NETIF           1
#define LWIP_NETIF_LOOPBACK         0
#define LWIP_HAVE_LOOPIF            0
#define LWIP_NETIF_TX_SINGLE_PBUF   1
#define LWIP_NETIF_HOSTNAME         0
#define LWIP_NETIF_STATUS_CALLBACK  0
#define LWIP_NETIF_LINK_CALLBACK    0
#define LWIP_CALLBACK_API           1
#define LWIP_COMPAT_SOCKETS         0
#define LWIP_STATS                  0
#define LWIP_TIMERS                 1
#define LWIP_DNS_SUPPORT_MDNS_QUERIES 0
#define LWIP_TCP_KEEPALIVE          0
/* WireGuard authenticates every byte before lwIP sees it.  Inbound checksums
 * prove nothing more and cost CPU on the PSP; outgoing ones are still written
 * for the server.  Same trade-off as the tested PSP tunnel ports. */
#define CHECKSUM_CHECK_IP           0
#define CHECKSUM_CHECK_TCP          0
#define LWIP_WND_SCALE              0
#define TCP_QUEUE_OOSEQ             1
#define LWIP_TCP_SACK_OUT           0
#define TCP_MSS                     1360
#define TCP_WND                     (32 * TCP_MSS)
#define TCP_SND_BUF                 (32 * TCP_MSS)
#define TCP_SND_QUEUELEN            (2 * (TCP_SND_BUF / TCP_MSS))
#define LWIP_TCP_RTO_TIME           1000
#define TCP_LISTEN_BACKLOG          0
#define DNS_TABLE_SIZE              4
#define DNS_MAX_NAME_LENGTH         128
#define MEMP_NUM_NETBUF             2
#define LWIP_PLATFORM_ASSERT(x)     do { } while (0)
#define LWIP_PLATFORM_DIAG(x)       do { } while (0)

#include <stdint.h>
uint32_t port_random(void);
#define LWIP_RAND() ((u32_t)port_random())

#endif
