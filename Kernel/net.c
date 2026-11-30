/* =============================================================================
 *  LumanovOS ag yigini
 *    Ethernet II  ARP (16 girdilik onbellek)  IPv4 (parcalama yok)
 *    ICMP echo (ping + yanit)  UDP  DHCP istemcisi  DNS (A kaydi)  SNTP
 *    TCP: istemci (3'lu el sikisma) + sunucu (dinle/kabul et), sirali alma,
 *    kayan pencereli gonderim (karsi tarafin penceresi, en cok 16 segment,
 *    zaman asiminda N-geri yeniden gonderme), FIN/RST
 *  "net" gorevi kartı 10 ms'de bir yoklar; sistem cagrilari net_chan
 *  kanalinda zaman asimli bekler (kesme kapali dongu yok).
 * ============================================================================= */
#include "net.h"
#include "abi.h"
#include "drivers.h"
#include "lib.h"
#include "mm.h"
#include "task.h"
#include "wm.h"
#include "gfx.h"

#define ETH_IP  0x0800
#define ETH_ARP 0x0806
#define P_ICMP  1
#define P_TCP   6
#define P_UDP   17
#define MAXSOCK 32
#define MAXUSOCK 16
#define RBUF    32768
#define MSS     1400

enum { T_CLOSED, T_SYN_SENT, T_EST, T_FIN_WAIT1, T_FIN_WAIT2, T_CLOSE_WAIT, T_LAST_ACK, T_LISTEN, T_SYN_RCVD };

struct tcb {
    int      state, owner;
    uint32_t rip;
    uint16_t lport, rport;
    uint32_t snd_una, snd_nxt, snd_max, rcv_nxt;
    uint32_t snd_wnd;               /* karsi tarafin bildirdigi pencere */
    int      parent;                /* kabul bekleyen baglanti: dinleme soketi + 1 */
    uint64_t born;
    uint8_t *rbuf;
    uint32_t rhead, rtail;          /* halka: rtail yazar, rhead okur */
    bool     fin;
};

static struct nic *nic;
static uint32_t my_ip, my_mask, my_gw, my_dns, dhcp_server, dhcp_offer, dhcp_xid;
static int dhcp_state;              /* 0 bos, 1 discover, 2 request, 3 bagli */
static uint64_t dhcp_last;
static int dhcp_tries;
static struct { uint32_t ip; uint8_t mac[6]; bool ok; } arp[16];
static int arp_next;
static int net_chan;
static uint16_t ip_id;
static uint64_t rx_pk, tx_pk, rx_by, tx_by;
static struct tcb socks[MAXSOCK];
static uint16_t next_port = 49152;

struct udp_pkt {
    uint32_t sip;
    uint16_t sport, len;
    uint8_t  data[1472];
};
struct udp_sock {
    bool     used;
    int      owner;
    uint16_t lport;
    uint32_t peer_ip;
    uint16_t peer_port;
    struct udp_pkt *q;          /* 4 paketlik kuyruk */
    uint8_t  head, tail;
};
static struct udp_sock usocks[MAXUSOCK];
/* bekleyenler */
static volatile bool ping_ok;
static uint16_t ping_id, ping_seq;
static uint16_t dns_id, dns_port = 53535;
static volatile uint32_t dns_result;
static volatile bool dns_done;
static volatile uint64_t ntp_result;

static const uint8_t bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

static inline void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static inline void put32(uint8_t *p, uint32_t v) { put16(p, (uint16_t)(v >> 16)); put16(p + 2, (uint16_t)v); }
static inline uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static inline uint32_t get32(const uint8_t *p) { return (uint32_t)get16(p) << 16 | get16(p + 2); }

static uint32_t csum_add(uint32_t s, const uint8_t *p, int n) {
    for (int i = 0; i + 1 < n; i += 2) s += (uint32_t)(p[i] << 8 | p[i + 1]);
    if (n & 1) s += (uint32_t)p[n - 1] << 8;
    return s;
}
static uint16_t csum_fold(uint32_t s) {
    while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
    return (uint16_t)~s;
}

bool net_present(void) { return nic != 0; }
const char *net_driver_name(void) { return nic ? nic->name : "-"; }
void net_register_nic(struct nic *n) { if (!nic) nic = n; }

/* ------------------------------------------------------------ Ethernet / ARP */
static void eth_send(const uint8_t *dmac, uint16_t type, const uint8_t *data, int len) {
    uint8_t f[1514];
    if (len > 1500) return;
    memcpy(f, dmac, 6);
    memcpy(f + 6, nic->mac, 6);
    put16(f + 12, type);
    memcpy(f + 14, data, (size_t)len);
    int n = 14 + len;
    if (n < 60) { memset(f + n, 0, (size_t)(60 - n)); n = 60; }
    if (nic->send(f, n) == 0) { tx_pk++; tx_by += (uint64_t)n; }
}

static void arp_learn(uint32_t ip, const uint8_t *mac) {
    if (!ip) return;
    for (int i = 0; i < 16; i++) if (arp[i].ok && arp[i].ip == ip) { memcpy(arp[i].mac, mac, 6); return; }
    arp[arp_next].ip = ip;
    memcpy(arp[arp_next].mac, mac, 6);
    arp[arp_next].ok = true;
    arp_next = (arp_next + 1) % 16;
}

static bool arp_find(uint32_t ip, uint8_t *mac) {
    for (int i = 0; i < 16; i++) if (arp[i].ok && arp[i].ip == ip) { memcpy(mac, arp[i].mac, 6); return true; }
    return false;
}

static void arp_send(uint16_t op, const uint8_t *tmac, uint32_t tip) {
    uint8_t a[28];
    put16(a, 1); put16(a + 2, ETH_IP);
    a[4] = 6; a[5] = 4;
    put16(a + 6, op);
    memcpy(a + 8, nic->mac, 6);
    put32(a + 14, my_ip);
    memcpy(a + 18, op == 1 ? (const uint8_t *)"\0\0\0\0\0\0" : tmac, 6);
    put32(a + 24, tip);
    eth_send(op == 1 ? bcast : tmac, ETH_ARP, a, 28);
}

/* sonraki adimin MAC'i; block=true ise (sistem cagrisi) cevap beklenir */
static bool resolve(uint32_t dst, uint8_t *mac, bool block) {
    if (dst == 0xFFFFFFFF) { memcpy(mac, bcast, 6); return true; }
    uint32_t hop = (dst & my_mask) == (my_ip & my_mask) ? dst : my_gw;
    if (arp_find(hop, mac)) return true;
    for (int t = 0; t < 3; t++) {
        arp_send(1, 0, hop);
        if (!block) return false;
        for (int k = 0; k < 10; k++) {
            task_block_timeout(&net_chan, 50);
            if (arp_find(hop, mac)) return true;
        }
    }
    return false;
}

/* ------------------------------------------------------------ IPv4 */
static int ip_send(uint32_t dst, uint8_t proto, const uint8_t *data, int len, bool block) {
    uint8_t mac[6], p[1500];
    if (len > 1480) return -E_INVAL;
    if (!resolve(dst, mac, block)) return -E_NOENT;
    p[0] = 0x45; p[1] = 0;
    put16(p + 2, (uint16_t)(20 + len));
    put16(p + 4, ++ip_id);
    put16(p + 6, 0x4000);
    p[8] = 64; p[9] = proto;
    put16(p + 10, 0);
    put32(p + 12, my_ip);
    put32(p + 16, dst);
    put16(p + 10, csum_fold(csum_add(0, p, 20)));
    memcpy(p + 20, data, (size_t)len);
    eth_send(mac, ETH_IP, p, 20 + len);
    return 0;
}

static int udp_send(uint32_t dst, uint16_t sport, uint16_t dport, const uint8_t *data, int len, bool block) {
    uint8_t u[1480];
    if (len > 1472) return -E_INVAL;
    put16(u, sport); put16(u + 2, dport);
    put16(u + 4, (uint16_t)(8 + len));
    put16(u + 6, 0);                            /* IPv4'te saglama istege bagli */
    memcpy(u + 8, data, (size_t)len);
    return ip_send(dst, P_UDP, u, 8 + len, block);
}

/* ------------------------------------------------------------ DHCP */
static void dhcp_send(int type) {
    uint8_t d[300];
    memset(d, 0, sizeof d);
    d[0] = 1; d[1] = 1; d[2] = 6;
    put32(d + 4, dhcp_xid);
    put16(d + 10, 0x8000);                      /* yayinla cevap ver */
    memcpy(d + 28, nic->mac, 6);
    put32(d + 236, 0x63825363);
    uint8_t *o = d + 240;
    *o++ = 53; *o++ = 1; *o++ = (uint8_t)type;
    if (type == 3) {
        *o++ = 50; *o++ = 4; put32(o, dhcp_offer); o += 4;
        *o++ = 54; *o++ = 4; put32(o, dhcp_server); o += 4;
    }
    *o++ = 12; *o++ = 8; memcpy(o, "LumanovOS", 8); o += 8;
    *o++ = 55; *o++ = 3; *o++ = 1; *o++ = 3; *o++ = 6;
    *o++ = 255;
    uint32_t save = my_ip;
    my_ip = 0;
    udp_send(0xFFFFFFFF, 68, 67, d, (int)(o - d), false);
    my_ip = save;
}

static void dhcp_discover(void) {
    dhcp_xid = (uint32_t)pit_ticks() * 2654435761u ^ (uint32_t)nic->mac[5] << 8;
    dhcp_state = 1;
    dhcp_last = pit_ticks();
    dhcp_send(1);
}

static void dhcp_start(void) {
    if (!nic) return;
    dhcp_tries = 0;
    dhcp_discover();
}

static void ipstr(uint32_t ip, char *o, size_t n) {
    ksnprintf(o, n, "%u.%u.%u.%u", ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255);
}

static void dhcp_rx(const uint8_t *d, int len) {
    if (len < 240 || d[0] != 2 || get32(d + 4) != dhcp_xid || get32(d + 236) != 0x63825363) return;
    int type = 0;
    uint32_t mask = 0, gw = 0, dns = 0, server = 0;
    for (int i = 240; i < len && d[i] != 255;) {
        if (d[i] == 0) { i++; continue; }
        int t = d[i], l = d[i + 1];
        const uint8_t *v = d + i + 2;
        if (i + 2 + l > len) break;
        if (t == 53) type = v[0];
        if (t == 1 && l >= 4) mask = get32(v);
        if (t == 3 && l >= 4) gw = get32(v);
        if (t == 6 && l >= 4) dns = get32(v);
        if (t == 54 && l >= 4) server = get32(v);
        i += 2 + l;
    }
    if (type == 2 && dhcp_state == 1) {
        dhcp_offer = get32(d + 16);
        dhcp_server = server;
        dhcp_state = 2;
        dhcp_last = pit_ticks();
        dhcp_send(3);
    } else if (type == 5 && dhcp_state == 2) {
        my_ip = get32(d + 16);
        my_mask = mask ? mask : 0xFFFFFF00;
        my_gw = gw;
        my_dns = dns ? dns : gw;
        dhcp_state = 3;
        char a[20], b[64];
        ipstr(my_ip, a, sizeof a);
        kprintf("[net] DHCP: %s, ag gecidi ", a);
        ipstr(my_gw, b, sizeof b);
        kprintf("%s\n", b);
        ksnprintf(b, sizeof b, "Kablolu ağ bağlandı. IP adresi: %s", a);
        wm_notify("Ağ bağlandı", b, -1);
        task_wakeup(&net_chan);
    } else if (type == 6) {
        dhcp_state = 0;
    }
}

/* ------------------------------------------------------------ TCP */
static void tcp_out(struct tcb *t, uint8_t flags, const uint8_t *data, int len, uint32_t seq) {
    uint8_t s[1480], ph[12];
    int hl = flags & 0x02 ? 24 : 20;
    put16(s, t->lport); put16(s + 2, t->rport);
    put32(s + 4, seq);
    put32(s + 8, t->rcv_nxt);
    s[12] = (uint8_t)((hl / 4) << 4);
    s[13] = flags;
    uint32_t used = t->rtail - t->rhead, win = RBUF - 1 - used;
    put16(s + 14, (uint16_t)(win > 65535 ? 65535 : win));
    put16(s + 16, 0); put16(s + 18, 0);
    if (hl == 24) { s[20] = 2; s[21] = 4; put16(s + 22, MSS); }
    memcpy(s + hl, data, (size_t)len);
    put32(ph, my_ip); put32(ph + 4, t->rip);
    ph[8] = 0; ph[9] = P_TCP; put16(ph + 10, (uint16_t)(hl + len));
    put16(s + 16, csum_fold(csum_add(csum_add(0, ph, 12), s, hl + len)));
    ip_send(t->rip, P_TCP, s, hl + len, false);
}

static void tcp_rx(uint32_t src, const uint8_t *s, int len) {
    if (len < 20) return;
    uint16_t sp = get16(s), dp = get16(s + 2);
    uint32_t seq = get32(s + 4), ack = get32(s + 8);
    int hl = (s[12] >> 4) * 4;
    uint8_t fl = s[13];
    if (hl < 20 || hl > len) return;
    const uint8_t *data = s + hl;
    int dl = len - hl;
    struct tcb *t = 0;
    for (int i = 0; i < MAXSOCK; i++)
        if (socks[i].state != T_CLOSED && socks[i].state != T_LISTEN && socks[i].lport == dp &&
            socks[i].rport == sp && socks[i].rip == src) t = &socks[i];
    if (!t) {
        /* yeni baglanti istegi (SYN) dinlenen bir porta mi? */
        if ((fl & 0x12) != 0x02) return;
        int li = -1, pending = 0;
        for (int i = 0; i < MAXSOCK; i++) if (socks[i].state == T_LISTEN && socks[i].lport == dp) li = i;
        if (li < 0) return;
        for (int i = 0; i < MAXSOCK; i++) if (socks[i].rbuf && socks[i].parent == li + 1) pending++;
        if (pending >= 4) return;
        for (int i = 0; i < MAXSOCK; i++) if (!socks[i].rbuf) { t = &socks[i]; break; }
        if (!t) return;
        memset(t, 0, sizeof *t);
        if (!(t->rbuf = kmalloc(RBUF))) return;
        t->owner = socks[li].owner;
        t->parent = li + 1;
        t->rip = src; t->rport = sp; t->lport = dp;
        t->rcv_nxt = seq + 1;
        uint32_t iss = (uint32_t)(pit_ticks() * 64000 + 7919);
        t->snd_una = iss;
        t->snd_nxt = t->snd_max = iss + 1;
        t->snd_wnd = get16(s + 14);
        t->born = pit_ticks();
        t->state = T_SYN_RCVD;
        tcp_out(t, 0x12, 0, 0, iss);                        /* SYN | ACK */
        return;
    }
    if (fl & 0x04) { t->state = T_CLOSED; t->fin = true; task_wakeup(&net_chan); return; }   /* RST */
    if (t->state == T_SYN_RCVD) {
        if (fl & 0x02) { tcp_out(t, 0x12, 0, 0, t->snd_una); return; }   /* SYN tekrari: SYN-ACK yinele */
        if (!(fl & 0x10) || ack != t->snd_nxt) return;
        t->snd_una = ack;
        t->state = T_EST;
        task_wakeup(&net_chan);
    }
    if (t->state == T_SYN_SENT) {
        if ((fl & 0x12) == 0x12 && ack == t->snd_nxt) {
            t->rcv_nxt = seq + 1;
            t->snd_una = ack;
            t->snd_wnd = get16(s + 14);
            t->state = T_EST;
            tcp_out(t, 0x10, 0, 0, t->snd_nxt);
            task_wakeup(&net_chan);
        }
        return;
    }
    if (fl & 0x10) {
        t->snd_wnd = get16(s + 14);
        if ((int32_t)(ack - t->snd_una) > 0 && (int32_t)(ack - t->snd_max) <= 0) {
            t->snd_una = ack;
            if ((int32_t)(ack - t->snd_nxt) > 0) t->snd_nxt = ack;   /* geri sarmadan sonra gelen gec ACK */
        }
    }
    if (t->state == T_FIN_WAIT1 && t->snd_una == t->snd_nxt) t->state = T_FIN_WAIT2;
    if (t->state == T_LAST_ACK && t->snd_una == t->snd_nxt) t->state = T_CLOSED;
    bool need_ack = false;
    if (dl > 0) {
        if (seq == t->rcv_nxt) {
            uint32_t space = RBUF - 1 - (t->rtail - t->rhead);
            int take = dl < (int)space ? dl : (int)space;
            for (int i = 0; i < take; i++) t->rbuf[(t->rtail + (uint32_t)i) % RBUF] = data[i];
            t->rtail += (uint32_t)take;
            t->rcv_nxt += (uint32_t)take;
        }
        need_ack = true;
    }
    if ((fl & 0x01) && seq + (uint32_t)dl == t->rcv_nxt) {      /* FIN */
        t->rcv_nxt++;
        t->fin = true;
        if (t->state == T_EST) t->state = T_CLOSE_WAIT;
        else if (t->state == T_FIN_WAIT1 || t->state == T_FIN_WAIT2) t->state = T_CLOSED;
        need_ack = true;
    }
    if (need_ack) tcp_out(t, 0x10, 0, 0, t->snd_nxt);
    task_wakeup(&net_chan);
}

/* ------------------------------------------------------------ alma */
static void ip_rx(const uint8_t *eth, const uint8_t *p, int len) {
    if (len < 20 || (p[0] >> 4) != 4) return;
    int hl = (p[0] & 15) * 4, tl = get16(p + 2);
    if (tl > len || hl < 20 || tl < hl) return;
    uint32_t src = get32(p + 12), dst = get32(p + 16);
    if (my_ip && dst != my_ip && dst != 0xFFFFFFFF && dst != (my_ip | ~my_mask)) return;
    if ((get16(p + 6) & 0x3FFF) != 0) return;               /* parcalar desteklenmiyor */
    if (my_ip && (src & my_mask) == (my_ip & my_mask)) arp_learn(src, eth + 6);
    const uint8_t *d = p + hl;
    int dl = tl - hl;
    if (p[9] == P_ICMP && dl >= 8) {
        if (d[0] == 8 && my_ip) {                           /* echo istegi -> yanit */
            uint8_t r[1480];
            if (dl > 1480) return;
            memcpy(r, d, (size_t)dl);
            r[0] = 0;
            put16(r + 2, 0);
            put16(r + 2, csum_fold(csum_add(0, r, dl)));
            ip_send(src, P_ICMP, r, dl, false);
        } else if (d[0] == 0 && get16(d + 4) == ping_id && get16(d + 6) == ping_seq) {
            ping_ok = true;
            task_wakeup(&net_chan);
        }
    } else if (p[9] == P_UDP && dl >= 8) {
        uint16_t dport = get16(d + 2);
        const uint8_t *u = d + 8;
        int ul = get16(d + 4) - 8;
        if (ul < 0 || ul > dl - 8) return;
        if (dport == 68) dhcp_rx(u, ul);
        else if (dport == dns_port && ul > 12 && get16(u) == dns_id) {
            int qd = get16(u + 4), an = get16(u + 6), o = 12;
            for (int q = 0; q < qd && o < ul; q++) {
                while (o < ul && u[o]) { if ((u[o] & 0xC0) == 0xC0) { o++; break; } o += u[o] + 1; }
                o += 5;
            }
            for (int a = 0; a < an && o + 10 < ul; a++) {
                if ((u[o] & 0xC0) == 0xC0) o += 2;
                else { while (o < ul && u[o]) o += u[o] + 1; o++; }
                if (o + 10 > ul) break;
                int type = get16(u + o), rl = get16(u + o + 8);
                o += 10;
                if (type == 1 && rl == 4 && o + 4 <= ul) { dns_result = get32(u + o); break; }
                o += rl;
            }
            dns_done = true;
            task_wakeup(&net_chan);
        } else if (dport == 12300 && ul >= 48) {
            ntp_result = get32(u + 40);
            task_wakeup(&net_chan);
        } else {
            uint16_t sport = get16(d);
            for (int i = 0; i < MAXUSOCK; i++) {
                struct udp_sock *us = &usocks[i];
                if (!us->used || us->lport != dport || !us->q) continue;
                uint8_t nx = (us->tail + 1) & 3;
                if (nx != us->head && ul <= 1472) {
                    us->q[us->tail].sip   = src;
                    us->q[us->tail].sport = sport;
                    us->q[us->tail].len   = (uint16_t)ul;
                    memcpy(us->q[us->tail].data, u, (size_t)ul);
                    us->tail = nx;
                    task_wakeup(&net_chan);
                }
            }
        }
    } else if (p[9] == P_TCP) {
        tcp_rx(src, d, dl);
    }
}

static void poll_nic(void) {
    static uint8_t f[1600];
    int n;
    while ((n = nic->recv(f)) > 0) {
        rx_pk++;
        rx_by += (uint64_t)n;
        if (n < 14) continue;
        uint16_t type = get16(f + 12);
        if (type == ETH_ARP && n >= 42) {
            const uint8_t *a = f + 14;
            uint32_t sip = get32(a + 14), tip = get32(a + 24);
            arp_learn(sip, a + 8);
            if (get16(a + 6) == 1 && my_ip && tip == my_ip) arp_send(2, a + 8, sip);
            task_wakeup(&net_chan);
        } else if (type == ETH_IP) {
            ip_rx(f, f + 14, n - 14);
        }
    }
}

static int net_main(void *arg) {
    (void)arg;
    bool link_was = false;
    for (;;) {
        poll_nic();
        bool link = nic->link();
        if (link && !link_was && dhcp_state != 3) dhcp_start();
        if (!link && link_was && dhcp_state == 3) {
            dhcp_state = 0;
            my_ip = 0;
            wm_notify("Ağ bağlantısı kesildi", "Ethernet kablosu çıkarıldı.", -1);
        }
        link_was = link;
        if ((dhcp_state == 1 || dhcp_state == 2) && pit_ticks() - dhcp_last > 2 * pit_hz()) {
            if (++dhcp_tries > 10) dhcp_state = 0;      /* vazgec: Ayarlar'dan yenilenebilir */
            else dhcp_discover();
        }
        task_block_timeout(&net_chan, 10);
        /* gorev her uyandiginda tekrar yoklar; sistem cagrilari da uyandirir */
    }
    return 0;
}

void net_start(void) {
    if (!nic) return;
    task_create_kernel("net", net_main, 0);
}

/* ------------------------------------------------------------ sistem cagrisi yardimcilari */
static int dns_query(const char *name, uint32_t *out) {
    uint32_t a = 0;
    int parts = 0, v = -1;
    bool numeric = true;
    for (const char *p = name;; p++) {                  /* "1.2.3.4" ? */
        if (*p >= '0' && *p <= '9') { v = (v < 0 ? 0 : v) * 10 + (*p - '0'); if (v > 255) numeric = false; }
        else if ((*p == '.' || !*p) && v >= 0) { a = a << 8 | (uint32_t)v; parts++; v = -1; }
        else { numeric = false; break; }
        if (!*p) break;
    }
    if (numeric && parts == 4) { *out = a; return 0; }
    if (dhcp_state != 3 || !my_dns) return -E_NOENT;
    uint8_t q[300];
    int o = 12;
    memset(q, 0, 12);
    dns_id = (uint16_t)(pit_ticks() * 31 + 7);
    put16(q, dns_id);
    put16(q + 2, 0x0100);
    put16(q + 4, 1);
    for (const char *s = name; *s;) {
        const char *e = s;
        while (*e && *e != '.') e++;
        int l = (int)(e - s);
        if (l == 0 || l > 63 || o + l + 6 > (int)sizeof q) return -E_INVAL;
        q[o++] = (uint8_t)l;
        memcpy(q + o, s, (size_t)l);
        o += l;
        s = *e ? e + 1 : e;
    }
    q[o++] = 0;
    put16(q + o, 1); put16(q + o + 2, 1);
    o += 4;
    for (int t = 0; t < 3; t++) {
        dns_done = false;
        dns_result = 0;
        udp_send(my_dns, dns_port, 53, q, o, true);
        for (int k = 0; k < 20 && !dns_done; k++) task_block_timeout(&net_chan, 100);
        if (dns_done) break;
    }
    if (!dns_result) return -E_NOENT;
    *out = dns_result;
    return 0;
}

static int64_t ping(uint32_t ip, uint64_t timeout) {
    if (dhcp_state != 3) return -E_NOENT;
    uint8_t m[40];
    memset(m, 0, sizeof m);
    ping_id = 0x4C4D;
    ping_seq++;
    m[0] = 8;
    put16(m + 4, ping_id);
    put16(m + 6, ping_seq);
    memcpy(m + 8, "LumanovOS ping test 0123456789", 30);
    put16(m + 2, csum_fold(csum_add(0, m, 38)));
    ping_ok = false;
    uint64_t t0 = pit_ticks();
    if (ip_send(ip, P_ICMP, m, 38, true) < 0) return -E_NOENT;
    uint64_t end = pit_ticks() + timeout * pit_hz() / 1000;
    while (!ping_ok && pit_ticks() < end) task_block_timeout(&net_chan, 20);
    if (!ping_ok) return -E_AGAIN;
    return (int64_t)((pit_ticks() - t0) * 1000 / pit_hz());
}

static int64_t ntp_sync(void) {
    uint32_t ip;
    if (dns_query("pool.ntp.org", &ip) < 0) return -E_NOENT;
    uint8_t p[48];
    memset(p, 0, sizeof p);
    p[0] = 0x23;                                    /* LI 0, surum 4, istemci */
    for (int t = 0; t < 3; t++) {
        ntp_result = 0;
        udp_send(ip, 12300, 123, p, 48, true);
        for (int k = 0; k < 20 && !ntp_result; k++) task_block_timeout(&net_chan, 100);
        if (ntp_result) break;
    }
    if (!ntp_result) return -E_AGAIN;
    uint64_t unix = ntp_result - 2208988800ULL;
    time_set(unix);
    return (int64_t)unix;
}

static struct tcb *sock_get(uint64_t s) {
    if (s >= MAXSOCK || socks[s].owner != current->pid || !socks[s].rbuf) return 0;
    return &socks[s];
}

static void sock_free(struct tcb *t) {
    if (t->rbuf) kfree(t->rbuf);
    memset(t, 0, sizeof *t);
}

static int64_t tcp_open(uint32_t ip, uint16_t port) {
    if (dhcp_state != 3) return -E_NOENT;
    int s = -1;
    for (int i = 0; i < MAXSOCK; i++) if (!socks[i].rbuf) { s = i; break; }
    if (s < 0) return -E_AGAIN;
    struct tcb *t = &socks[s];
    memset(t, 0, sizeof *t);
    if (!(t->rbuf = kmalloc(RBUF))) return -E_NOMEM;
    uint8_t mac[6];
    if (!resolve(ip, mac, true)) { sock_free(t); return -E_NOENT; }
    t->owner = current->pid;
    t->rip = ip;
    t->rport = port;
    t->lport = next_port++;
    if (next_port > 65000) next_port = 49152;
    uint32_t iss = (uint32_t)(pit_ticks() * 64000 + 1);
    t->snd_una = iss;
    t->snd_nxt = t->snd_max = iss + 1;
    t->state = T_SYN_SENT;
    for (int tr = 0; tr < 4 && t->state == T_SYN_SENT; tr++) {
        tcp_out(t, 0x02, 0, 0, iss);
        for (int k = 0; k < 10 && t->state == T_SYN_SENT; k++) task_block_timeout(&net_chan, 100);
    }
    if (t->state != T_EST) { sock_free(t); return -E_AGAIN; }
    return s;
}

/* Kayan pencere: karsi tarafin penceresi kadar (en cok 16 segment) yolda veri;
 * ACK gelmezse snd_una'dan itibaren yeniden gonder (N-geri). Kullanici tamponu
 * sistem cagrisi boyunca gecerli oldugundan ayrica gonderim tamponu gerekmez. */
static int64_t tcp_send(struct tcb *t, const uint8_t *buf, uint64_t len) {
    uint32_t base = t->snd_una;
    t->snd_nxt = base;
    int stalls = 0;
    while ((uint64_t)(t->snd_una - base) < len) {
        if (t->state != T_EST && t->state != T_CLOSE_WAIT) {
            uint64_t ok = t->snd_una - base;
            return ok ? (int64_t)ok : -E_IO;
        }
        uint32_t wnd = t->snd_wnd < 16 * MSS ? t->snd_wnd : 16 * MSS;
        while ((uint64_t)(t->snd_nxt - base) < len) {
            uint32_t inflight = t->snd_nxt - t->snd_una;
            uint64_t off = t->snd_nxt - base;
            int n = len - off > MSS ? MSS : (int)(len - off);
            if (inflight && inflight + (uint32_t)n > wnd) break;    /* bos yoldaysa 1 segment (pencere yoklamasi) */
            tcp_out(t, 0x18, buf + off, n, t->snd_nxt);            /* PSH | ACK */
            t->snd_nxt += (uint32_t)n;
            if ((int32_t)(t->snd_nxt - t->snd_max) > 0) t->snd_max = t->snd_nxt;
        }
        uint32_t before = t->snd_una;
        int rto = 25 << (stalls < 4 ? stalls : 4);                   /* 100 ms .. 1.6 s (tick: 4 ms) */
        for (int k = 0; k < rto && t->snd_una == before && t->state != T_CLOSED; k++)
            task_block_timeout(&net_chan, 4);
        if (t->snd_una != before) { stalls = 0; continue; }
        if (++stalls > 8) return -E_IO;
        t->snd_nxt = t->snd_una;                                    /* zaman asimi: yeniden gonder */
    }
    return (int64_t)len;
}

static int64_t tcp_recv(struct tcb *t, uint8_t *buf, uint64_t len, uint64_t timeout) {
    uint64_t end = pit_ticks() + timeout * pit_hz() / 1000;
    while (t->rtail == t->rhead && !t->fin && t->state != T_CLOSED && pit_ticks() < end)
        task_block_timeout(&net_chan, 20);
    if (t->rtail == t->rhead) return t->fin || t->state == T_CLOSED ? 0 : -E_AGAIN;
    bool was_full = RBUF - 1 - (t->rtail - t->rhead) < MSS;
    uint64_t n = 0;
    while (n < len && t->rhead != t->rtail) buf[n++] = t->rbuf[t->rhead++ % RBUF];
    if (was_full && t->state == T_EST) tcp_out(t, 0x10, 0, 0, t->snd_nxt);  /* pencere acildi */
    return (int64_t)n;
}

static void tcp_close(struct tcb *t) {
    if (t->state == T_LISTEN) {                                     /* bekleyen baglantilari da birak */
        int li = (int)(t - socks);
        for (int i = 0; i < MAXSOCK; i++)
            if (socks[i].rbuf && socks[i].parent == li + 1) {
                tcp_out(&socks[i], 0x14, 0, 0, socks[i].snd_nxt);
                sock_free(&socks[i]);
            }
    }
    if (t->state == T_EST || t->state == T_CLOSE_WAIT) {
        t->state = t->state == T_EST ? T_FIN_WAIT1 : T_LAST_ACK;
        tcp_out(t, 0x11, 0, 0, t->snd_nxt);                 /* FIN | ACK */
        t->snd_nxt++;
        for (int k = 0; k < 10 && t->state != T_CLOSED && t->state != T_FIN_WAIT2; k++) task_block_timeout(&net_chan, 50);
    }
    sock_free(t);
}

void net_task_exit(int pid) {
    for (int i = 0; i < MAXSOCK; i++)
        if (socks[i].rbuf && socks[i].owner == pid) {
            if (socks[i].state == T_EST) tcp_out(&socks[i], 0x14, 0, 0, socks[i].snd_nxt);   /* RST */
            sock_free(&socks[i]);
        }
    for (int i = 0; i < MAXUSOCK; i++)
        if (usocks[i].used && usocks[i].owner == pid) {
            kfree(usocks[i].q);
            memset(&usocks[i], 0, sizeof usocks[i]);
        }
}

void    *net_wait_chan(void) { return &net_chan; }
uint32_t net_dns_ip(void)    { return my_dns ? my_dns : 0x08080808u; }
uint32_t net_my_ip(void)     { return my_ip; }

int64_t net_k_tcp_connect(uint32_t ip, uint16_t port) {
    if (!nic) return -E_NOSYS;
    return tcp_open(ip, port);
}

int64_t net_k_tcp_send(int s, const void *buf, uint64_t len) {
    struct tcb *t = sock_get((uint64_t)s);
    if (!t) return -E_BADF;
    return tcp_send(t, (const uint8_t *)buf, len);
}

int64_t net_k_tcp_recv(int s, void *buf, uint64_t len, bool nonblock) {
    struct tcb *t = sock_get((uint64_t)s);
    if (!t) return -E_BADF;
    if (nonblock) {
        if (t->rtail == t->rhead) return t->fin || t->state == T_CLOSED ? 0 : -E_AGAIN;
        bool was_full = RBUF - 1 - (t->rtail - t->rhead) < MSS;
        uint64_t n = 0;
        uint8_t *dst = buf;
        while (n < len && t->rhead != t->rtail) dst[n++] = t->rbuf[t->rhead++ % RBUF];
        if (was_full && t->state == T_EST) tcp_out(t, 0x10, 0, 0, t->snd_nxt);
        return (int64_t)n;
    }
    return tcp_recv(t, (uint8_t *)buf, len, 15000);
}

int64_t net_k_tcp_poll(int s) {
    struct tcb *t = sock_get((uint64_t)s);
    if (!t) return -E_BADF;
    if (t->rtail != t->rhead) return (int64_t)(t->rtail - t->rhead);
    return t->fin || t->state == T_CLOSED ? -E_IO : 0;
}

void net_k_tcp_close(int s) {
    struct tcb *t = sock_get((uint64_t)s);
    if (t) tcp_close(t);
}

int net_k_udp_open(void) {
    for (int i = 0; i < MAXUSOCK; i++) {
        if (usocks[i].used) continue;
        struct udp_pkt *q = kcalloc(4, sizeof(struct udp_pkt));
        if (!q) return -E_NOMEM;
        memset(&usocks[i], 0, sizeof usocks[i]);
        usocks[i].used  = true;
        usocks[i].owner = current->pid;
        usocks[i].lport = next_port++;
        if (next_port > 65000) next_port = 49152;
        usocks[i].q     = q;
        return i;
    }
    return -E_AGAIN;
}

int net_k_udp_connect(int u, uint32_t ip, uint16_t port) {
    if (u < 0 || u >= MAXUSOCK || !usocks[u].used) return -E_BADF;
    usocks[u].peer_ip   = ip;
    usocks[u].peer_port = port;
    return 0;
}

int64_t net_k_udp_sendto(int u, uint32_t ip, uint16_t port, const void *buf, int len) {
    if (u < 0 || u >= MAXUSOCK || !usocks[u].used || !nic) return -E_BADF;
    if (len < 0 || len > 1460) return -E_INVAL;
    if (!ip) { ip = usocks[u].peer_ip; port = usocks[u].peer_port; }
    if (!ip || dhcp_state != 3) return -E_IO;
    udp_send(ip, usocks[u].lport, port, buf, len, false);
    return len;
}

int64_t net_k_udp_recvfrom(int u, void *buf, int maxlen, uint32_t *src_ip, uint16_t *src_port, bool nonblock) {
    if (u < 0 || u >= MAXUSOCK || !usocks[u].used) return -E_BADF;
    struct udp_sock *us = &usocks[u];
    uint64_t end = pit_ticks() + 5 * pit_hz();
    while (us->head == us->tail) {
        poll_nic();
        if (us->head != us->tail) break;
        if (nonblock || pit_ticks() >= end) return -E_AGAIN;
        if (current->killed) return -E_INTR;
        task_block_timeout(&net_chan, 20);
    }
    struct udp_pkt *pk = &us->q[us->head];
    int cp = pk->len < maxlen ? pk->len : maxlen;
    memcpy(buf, pk->data, (size_t)cp);
    if (src_ip)   *src_ip   = pk->sip;
    if (src_port) *src_port = pk->sport;
    us->head = (us->head + 1) & 3;
    return cp;
}

bool net_k_udp_readable(int u) {
    if (u < 0 || u >= MAXUSOCK || !usocks[u].used) return false;
    poll_nic();
    return usocks[u].head != usocks[u].tail;
}

void net_k_udp_close(int u) {
    if (u < 0 || u >= MAXUSOCK || !usocks[u].used) return;
    kfree(usocks[u].q);
    memset(&usocks[u], 0, sizeof usocks[u]);
}

static bool uok(uint64_t p, uint64_t len) { return p >= USER_BASE && p + len <= USER_END && p + len >= p; }

int64_t net_syscall(uint64_t op, uint64_t a, uint64_t b, uint64_t c) {
    if (op == NET_INFO) {
        if (!uok(a, sizeof(struct lum_netinfo))) return -E_FAULT;
        struct lum_netinfo *n = (void *)a;
        memset(n, 0, sizeof *n);
        if (!nic) return 0;
        n->present = 1;
        memcpy(n->mac, nic->mac, 6);
        n->link = nic->link();
        n->configured = dhcp_state == 3;
        n->ip = my_ip; n->mask = my_mask; n->gw = my_gw; n->dns = my_dns;
        n->rx_packets = rx_pk; n->tx_packets = tx_pk; n->rx_bytes = rx_by; n->tx_bytes = tx_by;
        strlcpy(n->driver, nic->name, sizeof n->driver);
        return 0;
    }
    if (!nic) return -E_NOSYS;
    switch (op) {
    case NET_DHCP:
        dhcp_start();
        for (int k = 0; k < 60 && dhcp_state != 3; k++) task_block_timeout(&net_chan, 100);
        return dhcp_state == 3 ? 0 : -E_AGAIN;
    case NET_PING:
        return ping((uint32_t)a, b ? b : 2000);
    case NET_RESOLVE: {
        char name[128];
        if (!uok(a, 1) || !uok(b, 4)) return -E_FAULT;
        size_t i = 0;
        for (; i < sizeof name - 1 && uok(a + i, 1) && ((char *)a)[i]; i++) name[i] = ((char *)a)[i];
        name[i] = '\0';
        uint32_t ip;
        int r = dns_query(name, &ip);
        if (r < 0) return r;
        *(uint32_t *)b = ip;
        return 0;
    }
    case NET_NTP:
        return ntp_sync();
    case NET_TCP_OPEN:
        return tcp_open((uint32_t)a, (uint16_t)b);
    case NET_TCP_SEND: {
        struct tcb *t = sock_get(a);
        if (!t) return -E_BADF;
        if (!uok(b, c)) return -E_FAULT;
        return tcp_send(t, (const uint8_t *)b, c);
    }
    case NET_TCP_RECV: {
        struct tcb *t = sock_get(a);
        if (!t) return -E_BADF;
        if (!uok(b, c)) return -E_FAULT;
        return tcp_recv(t, (uint8_t *)b, c, 10000);
    }
    case NET_TCP_LISTEN: {
        if (!a || a > 65535) return -E_INVAL;
        if (current->uid != 0 && a < 1024) return -E_PERM;          /* ayricalikli portlar */
        for (int i = 0; i < MAXSOCK; i++) if (socks[i].state == T_LISTEN && socks[i].lport == a) return -E_BUSY;
        int sn = -1;
        for (int i = 0; i < MAXSOCK; i++) if (!socks[i].rbuf) { sn = i; break; }
        if (sn < 0) return -E_AGAIN;
        struct tcb *t = &socks[sn];
        memset(t, 0, sizeof *t);
        if (!(t->rbuf = kmalloc(64))) return -E_NOMEM;
        t->owner = current->pid;
        t->lport = (uint16_t)a;
        t->state = T_LISTEN;
        return sn;
    }
    case NET_TCP_ACCEPT: {
        struct tcb *l = sock_get(a);
        if (!l || l->state != T_LISTEN) return -E_INVAL;
        uint64_t end = pit_ticks() + b * pit_hz() / 1000;
        for (;;) {
            for (int i = 0; i < MAXSOCK; i++) {
                struct tcb *t = &socks[i];
                if (!t->rbuf || t->parent != (int)a + 1) continue;
                if (t->state == T_EST || t->state == T_CLOSE_WAIT) { t->parent = 0; return i; }
                if (t->state == T_CLOSED || pit_ticks() - t->born > 5 * pit_hz()) sock_free(t);   /* yarim kalmis */
            }
            if (pit_ticks() >= end) return -E_AGAIN;
            task_block_timeout(&net_chan, 20);
        }
    }
    case NET_TCP_POLL: {
        struct tcb *t = sock_get(a);
        if (!t) return -E_BADF;
        if (t->rtail != t->rhead) return (int64_t)(t->rtail - t->rhead);
        return t->fin || t->state == T_CLOSED ? -E_IO : 0;
    }
    case NET_TCP_CLOSE: {
        struct tcb *t = sock_get(a);
        if (!t) return -E_BADF;
        tcp_close(t);
        return 0;
    }
    }
    return -E_INVAL;
}
