#pragma once
/* Ag yigini: Ethernet, ARP, IPv4, ICMP, UDP, DHCP, DNS, NTP, TCP (istemci).
 * Kart suruculeri (e1000 ...) struct nic ile kaydolur; "net" kernel gorevi
 * gelen paketleri 10 ms'de bir yoklar, sistem cagrilari net kanalinda bekler. */
#include <stdbool.h>
#include <stdint.h>

struct nic {
    const char *name;               /* "Intel e1000" */
    uint8_t mac[6];
    bool (*link)(void);
    int  (*send)(const void *frame, int len);
    int  (*recv)(void *buf);        /* paket uzunlugu ya da 0 */
};

void    net_register_nic(struct nic *n);
void    e1000_init(void);
void    rtl8169_init(void);
void    rtl8139_init(void);
void    virtio_net_init(void);
const char *net_driver_name(void);
void    net_start(void);                /* gorev + DHCP */
int64_t net_syscall(uint64_t op, uint64_t a, uint64_t b, uint64_t c);
void    net_task_exit(int pid);
bool    net_present(void);
void   *net_wait_chan(void);
uint32_t net_dns_ip(void);
uint32_t net_my_ip(void);

/* Kernel ici soket yardimcilari (Linux ABI katmani kullanir) */
int64_t net_k_tcp_connect(uint32_t ip, uint16_t port);
int64_t net_k_tcp_send(int s, const void *buf, uint64_t len);
int64_t net_k_tcp_recv(int s, void *buf, uint64_t len, bool nonblock);
int64_t net_k_tcp_poll(int s);
void    net_k_tcp_close(int s);

int     net_k_udp_open(void);
int     net_k_udp_connect(int u, uint32_t ip, uint16_t port);
int64_t net_k_udp_sendto(int u, uint32_t ip, uint16_t port, const void *buf, int len);
int64_t net_k_udp_recvfrom(int u, void *buf, int maxlen, uint32_t *src_ip, uint16_t *src_port, bool nonblock);
bool    net_k_udp_readable(int u);
void    net_k_udp_close(int u);
