/* The camera's Wi-Fi chip, a Broadcom BCM43362 on port 1 of the SD host
 * (sd.c), and the network behind it. Off unless EMU_WLAN is set.
 *
 * The camera runs its own Broadcom driver (0x7E88xxxx) and downloads the
 * chip's firmware (43362a2 220.10.27.0) into it. That firmware is not run:
 * its end of the host protocol is written here from the driver's side and
 * from the public bcmdhd, brcmfmac and WICED sources, so what the chip does
 * with a request is a guess wherever the driver does not pin it down.
 *
 * SDIO: function 0 is the CCCR, FBRs and CIS, function 1 a 32 KiB window on
 * the backplane plus the bridge's own registers from 0x10000, function 2 the
 * frame FIFO. The CIS carries the module maker's two tuples the driver
 * refuses to start without: the MAC address and a check of it.
 *
 * Frames on function 2 are SDPCM: a 12-byte header (length, its complement,
 * sequence, channel, next length, data offset, flow control, last sequence
 * the host may send), then on channel 0 a 16-byte CDC header (command,
 * length, flags with the request id in the top half, status), on 1 an event
 * and on 2 an Ethernet frame, both behind a 4-byte BDC header.
 *
 * EMU_WLAN=ssid[:passphrase][,ssid2...]  the access points in range ("1" is
 * one open network, emunet). The network on them is 192.168.77.0/24 with a
 * DHCP server and a name server that gives every name the gateway's address.
 * A TCP connection to the gateway goes to the same port on this computer's
 * 127.0.0.1; to anything else it is refused, so nothing the camera does
 * leaves this computer. Virtual time is held to real time while a connection
 * is open.
 *
 * EMU_WLAN_LOG=1 logs requests, events and connections, 2 every frame and
 * SDIO command. EMU_WLAN_PCAP=file records the Ethernet frames.
 * EMU_WLAN_NOISE=ms broadcasts an ARP request that often from another host
 * while the camera is on the network. EMU_WLAN_DHCP=0 is a network without a
 * DHCP server, and a number above 1 one that starts to answer that many
 * seconds after the camera joined. */
#include "emu.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static int on, logon, noise_ms, dhcp_on = 1;
static FILE *pcap;
static const uint8_t mac[6] = { 0x02, 0x45, 0x4d, 0x43, 0x36, 0x02 };
static const uint8_t gwmac[6] = { 0x02, 0x45, 0x4d, 0x00, 0x00, 0x01 };
static const uint8_t bcast[6] = { 255, 255, 255, 255, 255, 255 };

#define MS 1000000ull
#define LAN 0xC0A84D00u         /* 192.168.77.0 */
#define GW (LAN + 1)
#define LEASE (LAN + 50)

static uint16_t be16(const uint8_t *p) { return p[0] << 8 | p[1]; }
static uint32_t be32(const uint8_t *p) { return (uint32_t)be16(p) << 16 | be16(p + 2); }
static uint16_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return le16(p) | (uint32_t)le16(p + 2) << 16; }
static void pb16(uint8_t *p, uint32_t v) { p[0] = v >> 8; p[1] = v; }
static void pb32(uint8_t *p, uint32_t v) { pb16(p, v >> 16); pb16(p + 2, v); }
static void pl16(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; }
static void pl32(uint8_t *p, uint32_t v) { pl16(p, v); pl16(p + 2, v >> 16); }

#define LOG(l, ...) do { if (logon >= (l)) logmsg("wlan: " __VA_ARGS__); } while (0)

/* ---- frames to the host ---- */

typedef struct frame { struct frame *next; uint64_t at; uint32_t len; uint8_t d[]; } frame_t;
static frame_t *rxq;            /* in order of `at` */
static uint32_t rxpos;
static uint8_t rxseq, txseq;    /* ours, and the last one the host used */
static uint32_t intstatus, intmask;
static int running;             /* the ARM is out of reset */

/* one SDPCM frame, `delay` ns from now; order is kept */
static void to_host(int chan, const void *body, uint32_t n, uint64_t delay)
{
	frame_t *f = calloc(1, sizeof *f + 12 + n), **q = &rxq;
	f->at = emu_ns + delay;
	f->len = 12 + n;
	pl16(f->d, f->len);
	pl16(f->d + 2, ~f->len);
	f->d[5] = chan;
	f->d[7] = 12;
	if (n) memcpy(f->d + 12, body, n);
	while (*q && ((*q)->at <= f->at || (q == &rxq && rxpos))) q = &(*q)->next;
	f->next = *q;
	*q = f;
}

static int rx_ready(void) { return rxq && rxq->at <= emu_ns; }

static void rx_flush(void)
{
	while (rxq) { frame_t *f = rxq; rxq = f->next; free(f); }
	rxpos = 0;
}

/* function 2 reads: a frame may be taken in pieces, and the FIFO gives zeros
 * when it is empty */
static void f2_read(uint8_t *b, uint32_t n)
{
	memset(b, 0, n);
	if (!rx_ready()) return;
	frame_t *f = rxq;
	if (!rxpos) {
		f->d[4] = rxseq++;
		f->d[9] = txseq + 16;
	}
	uint32_t k = f->len - rxpos;
	if (k > n) k = n;
	memcpy(b, f->d + rxpos, k);
	rxpos += k;
	if (rxpos >= f->len) { rxq = f->next; rxpos = 0; free(f); }
}

/* ---- events ---- */

static uint8_t event_mask[16];
enum { E_SET_SSID = 0, E_AUTH = 3, E_DEAUTH_IND = 6, E_ASSOC = 7, E_ASSOC_IND = 8,
       E_DISASSOC = 11, E_LINK = 16, E_SCAN_COMPLETE = 26, E_PSK_SUP = 46 };

static void event_if(int type, int flags, int status, int reason, const uint8_t *addr, int ifidx, uint64_t delay)
{
	uint8_t b[4 + 14 + 10 + 48] = { 0x20 }, *e = b + 4;
	if (!(event_mask[type / 8] >> type % 8 & 1)) return;
	LOG(1, "event %d flags %d status %d reason %d\n", type, flags, status, reason);
	b[2] = ifidx;
	memcpy(e, mac, 6);
	memcpy(e + 6, mac, 6);
	e[6] ^= 2;
	pb16(e + 12, 0x886c);
	pb16(e + 14, 0x8001);
	pb16(e + 16, 5 + 48);
	memcpy(e + 19, "\x00\x10\x18", 3);
	pb16(e + 22, 1);
	e += 24;
	pb16(e, 1);
	pb16(e + 2, flags);
	pb32(e + 4, type);
	pb32(e + 8, status);
	pb32(e + 12, reason);
	if (addr) memcpy(e + 24, addr, 6);
	memcpy(e + 30, ifidx ? "wl0.1" : "wl0", ifidx ? 5 : 3);
	e[46] = ifidx;
	e[47] = ifidx;
	to_host(1, b, sizeof b, delay);
}
#define event(t, f, s, r, a, d) event_if(t, f, s, r, a, 0, d)

/* ---- the radio ---- */

static struct ap { char ssid[33], psk[65]; uint8_t bssid[6]; int chan, rssi; } aps[8];
static int naps;
static struct ap *joined;       /* associated with this one */
static int keyed;               /* and may pass data */
static uint64_t kick_at;        /* the AP gives up on the handshake */
static uint32_t v_wsec, v_wpa_auth, v_sup_wpa, v_ap;
static char v_pmk[65];
static int ap_up;

/* requests that only set or read back a value: WLC_* by number (a SET is the
 * GET plus one) and iovars by name */
static struct { char name[64]; uint8_t v[512]; uint32_t n; } vars[96];
static int nvars;
static uint8_t reg[320][64];

static void net_link(int up);

static void leave(void)
{
	if (joined) { LOG(1, "left %s\n", joined->ssid); net_link(0); }
	joined = NULL;
	keyed = 0;
	kick_at = 0;
}

static void join(const uint8_t *p, uint32_t n)
{
	uint32_t len = le32(p);
	char ssid[33] = "";
	if (len > 32) len = 32;
	memcpy(ssid, p + 4, len);
	leave();
	struct ap *a = NULL;
	for (int i = 0; i < naps; i++) if (!strcmp(aps[i].ssid, ssid)) a = &aps[i];
	if (n >= 42 && a && memcmp(p + 36, bcast, 6) && memcmp(p + 36, "\0\0\0\0\0\0", 6) && memcmp(p + 36, a->bssid, 6)) a = NULL;
	if (!a) {
		LOG(1, "join %s: no such network\n", ssid);
		event(E_SET_SSID, 0, 3, 0, NULL, 300 * MS);     /* NO_NETWORKS */
		return;
	}
	int wpa = a->psk[0] != 0;
	if (wpa != (v_wpa_auth != 0) || (wpa && !(v_wsec & 6))) {
		LOG(1, "join %s: security does not match (wsec %x, wpa_auth %x)\n", ssid, v_wsec, v_wpa_auth);
		event(E_SET_SSID, 0, 3, 0, NULL, 300 * MS);
		return;
	}
	joined = a;
	event(E_AUTH, 0, 0, 0, a->bssid, 40 * MS);
	event(E_ASSOC, 0, 0, 0, a->bssid, 60 * MS);
	event(E_LINK, 1, 0, 0, a->bssid, 80 * MS);
	event(E_SET_SSID, 0, 0, 0, a->bssid, 80 * MS);
	if (!wpa) keyed = 1;
	else if (v_sup_wpa && !strcmp(v_pmk, a->psk)) {
		keyed = 1;
		event(E_PSK_SUP, 0, 6, 0, a->bssid, 120 * MS);
	} else kick_at = emu_ns + 4000 * MS;
	/* data can reach the camera from here on, ahead of the events above */
	LOG(1, "joined %s%s\n", ssid, keyed ? "" : ": the WPA handshake is not being answered");
	if (keyed) net_link(1);
}

static uint32_t bss_info(uint8_t *b, const struct ap *a)
{
	static const uint8_t rates[12] = { 0x82, 0x84, 0x8b, 0x96, 12, 18, 24, 36, 48, 72, 96, 108 };
	static const uint8_t rsn[22] = { 0x30, 20, 1, 0, 0, 0x0f, 0xac, 4, 1, 0, 0, 0x0f, 0xac, 4, 1, 0, 0, 0x0f, 0xac, 2, 0, 0 };
	uint32_t ie = 0x80, n = ie + (a->psk[0] ? 24 : 0);
	memset(b, 0, n);
	pl32(b, 108);
	pl32(b + 4, n);
	memcpy(b + 8, a->bssid, 6);
	pl16(b + 0x0e, 100);
	pl16(b + 0x10, a->psk[0] ? 0x431 : 0x421);
	b[0x12] = strlen(a->ssid);
	memcpy(b + 0x13, a->ssid, b[0x12]);
	pl32(b + 0x34, 12);
	memcpy(b + 0x38, rates, 12);
	pl16(b + 0x48, 0x2b00 | a->chan);
	pl16(b + 0x4e, a->rssi);
	b[0x50] = -92;
	b[0x51] = 1;
	b[0x58] = a->chan;
	pl16(b + 0x74, ie);
	pl32(b + 0x78, n - ie);
	if (n > ie) memcpy(b + ie, rsn, sizeof rsn);
	return n;
}

/* a wl_scan_results block: length, version, count, then the networks */
static void scan_results(uint8_t *b, uint32_t cap)
{
	uint32_t n = 12, k = 0;
	for (int i = 0; i < naps && n + 0x98 <= cap; i++, k++) n += bss_info(b + n, &aps[i]);
	pl32(b, n);
	pl32(b + 4, 108);
	pl32(b + 8, k);
}

static int var_find(const char *name, int make)
{
	for (int i = 0; i < nvars; i++) if (!strcmp(vars[i].name, name)) return i;
	if (!make || nvars == 96) return -1;
	snprintf(vars[nvars].name, sizeof vars[0].name, "%s", name);
	return nvars++;
}

static int iovar(uint8_t *b, uint32_t len, int set)
{
	char full[64];
	int bss = 0;
	snprintf(full, sizeof full, "%.*s", (int)(len < 63 ? len : 63), (char *)b);
	uint32_t at = strlen(full) + 1;
	const char *name = full;
	if (at > len) return -5;
	if (!strncmp(name, "bsscfg:", 7)) {
		name += 7;
		if (at + 4 <= len) bss = le32(b + at);
		at += 4;
	}
	uint8_t v[512] = { 0 };
	uint32_t n = at < len ? len - at : 0;
	if (n > sizeof v) n = sizeof v;
	memcpy(v, b + at, n);
	uint32_t w = le32(v);
	LOG(1, "%s %s[%d] %u bytes %08x %08x\n", set ? "set" : "get", name, bss, n, w, le32(v + 4));

	if (!set) memset(b, 0, len);
	if (!strcmp(name, "event_msgs") && set) memcpy(event_mask, v, 16);
	else if (!strcmp(name, "wsec") && set && !bss) v_wsec = w;
	else if (!strcmp(name, "wpa_auth") && set && !bss) v_wpa_auth = w;
	else if (!strcmp(name, "sup_wpa") && set && !bss) v_sup_wpa = w;
	else if (!strcmp(name, "cur_etheraddr") && !set) { memcpy(b, mac, len < 6 ? len : 6); return 0; }
	else if (!strcmp(name, "bss") && set) {                 /* the camera's own access point, on interface 1 */
		if (n >= 8 && le32(v + 4) && !ap_up) {
			ap_up = 1;
			LOG(1, "access point up\n");
			event_if(E_LINK, 1, 0, 0, mac, 1, 50 * MS);
		} else if (n >= 8 && !le32(v + 4) && ap_up) {
			ap_up = 0;
			LOG(1, "access point down\n");
			event_if(E_LINK, 0, 0, 0, mac, 1, 5 * MS);
		}
	} else if (!strcmp(name, "iscan") && set) event(E_SCAN_COMPLETE, 0, 0, 0, NULL, 900 * MS);
	else if (!strcmp(name, "iscanresults") && !set) {
		if (len > 16) scan_results(b + 4, len - 4);
		return 0;
	} else if (!strcmp(name, "chanspecs") && !set) {
		if (len >= 4 + 11 * 4) {
			pl32(b, 11);
			for (int i = 1; i <= 11; i++) pl32(b + 4 * i, 0x2b00 | i);
		}
		return 0;
	}
	int i = var_find(name, set);
	if (set && i >= 0) { memcpy(vars[i].v, v, n); vars[i].n = n; }
	if (!set) {
		if (i >= 0) memcpy(b, vars[i].v, vars[i].n < len ? vars[i].n : len);
		else LOG(1, "%s has no value here, answered 0\n", name);
	}
	return 0;
}

static int wlc(uint32_t cmd, uint8_t *b, uint32_t len, int set, int ifidx)
{
	uint32_t w = len >= 4 ? le32(b) : 0;
	if (cmd == 262 || cmd == 263) return iovar(b, len, cmd == 263);
	LOG(1, "%s WLC %u if %d, %u bytes %08x\n", set ? "set" : "get", cmd, ifidx, len, w);
	if (!set) memset(b, 0, len);
	switch (cmd) {
	case 0: if (len >= 4) pl32(b, 0x14e46c77); return 0;
	case 1: if (len >= 4) pl32(b, 1); return 0;
	case 3: leave(); ap_up = 0; return 0;
	case 23:                                                /* GET_BSSID */
		if (!joined) return -17;                        /* BCME_NOTASSOCIATED */
		if (len >= 6) memcpy(b, joined->bssid, 6);
		return 0;
	case 26:                                                /* SET_SSID */
		if (v_ap && !naps) return 0;
		if (len < 36) return -14;
		join(b, len);
		return 0;
	case 50: event(E_SCAN_COMPLETE, 0, 0, 0, NULL, 900 * MS); return 0;
	case 51: if (len > 12) scan_results(b, len); return 0;
	case 52: leave(); return 0;
	case 118: v_ap = w; break;
	case 127: if (len >= 4) pl32(b, joined ? joined->rssi : 0); return 0;
	case 134: v_wsec = w; break;
	case 136: if (joined && len >= 4 + 0x98) bss_info(b + 4, joined); return joined ? 0 : -17;
	case 165: v_wpa_auth = w; break;
	case 215: case 235: if (len >= 4) pl32(b, 0x2b06); return 0;    /* the quietest channel */
	case 268:                                               /* SET_WSEC_PMK */
		if (len >= 4) snprintf(v_pmk, sizeof v_pmk, "%.*s", le16(b) > 64 ? 64 : le16(b), (char *)b + 4);
		return 0;
	}
	if (cmd >= 320) return -23;                             /* BCME_UNSUPPORTED */
	if (set) memcpy(reg[cmd], b, len < 64 ? len : 64);
	else if (cmd + 1 < 320) memcpy(b, reg[cmd + 1], len < 64 ? len : 64);
	return 0;
}

static void net_from_guest(const uint8_t *f, uint32_t n);

static void pcap_frame(const uint8_t *f, uint32_t n)
{
	if (!pcap) return;
	uint32_t h[4] = { emu_ns / 1000000000u, emu_ns / 1000 % 1000000u, n, n };
	fwrite(h, 4, 4, pcap);
	fwrite(f, 1, n, pcap);
	fflush(pcap);
}

/* one SDPCM frame from the host */
static void from_host(uint8_t *f, uint32_t len)
{
	int chan = f[5] & 15;
	uint32_t off = f[7];
	if (off < 12 || off > len) return;
	txseq = f[4];
	if (chan == 0 && len >= off + 16) {
		uint8_t b[16 + 8192] = { 0 };
		uint32_t have = len - off;
		if (have > sizeof b) have = sizeof b;
		memcpy(b, f + off, have);
		uint32_t n = le32(b + 4) & 0xffff, fl = le32(b + 8);
		if (n > 8192) n = 8192;
		int rc = wlc(le32(b), b + 16, n, fl >> 1 & 1, fl >> 12 & 15);
		if (rc) { LOG(1, "WLC %u refused, %d\n", le32(b), rc); fl |= 1; }
		pl32(b + 8, fl);
		pl32(b + 12, rc);
		to_host(0, b, 16 + n, MS / 5);
	} else if (chan == 2 && len >= off + 4) {
		uint32_t o = off + 4 + 4 * f[off + 3];
		if (o + 14 > len) return;
		if (logon > 1) logmsg("wlan: camera sends %u bytes, type %04x\n", len - o, be16(f + o + 12));
		pcap_frame(f + o, len - o);
		if (joined && keyed) net_from_guest(f + o, len - o);
		else LOG(1, "frame dropped: not on a network\n");
		to_host(0, NULL, 0, MS / 5);                    /* a bare header, for its credit */
	}
}

static uint8_t txb[16384];
static uint32_t txn;

static void f2_write(const uint8_t *b, uint32_t n)
{
	if (txn + n > sizeof txb) txn = 0;
	memcpy(txb + txn, b, n);
	txn += n;
	uint32_t len = le16(txb);
	if (len < 12 || (uint16_t)(len ^ le16(txb + 2)) != 0xffff) {
		LOG(1, "bad frame header %08x\n", le32(txb));
		txn = 0;
		return;
	}
	if (txn < len) return;          /* the rest comes with the next write */
	if (running) from_host(txb, len);
	txn = 0;
}

/* ---- the backplane ---- */

#define RAMSIZE 0x3c000u
static uint8_t ram[RAMSIZE];
static struct { uint32_t a, v; } bp[256];
static int nbp;

static uint32_t *bp_reg(uint32_t a)
{
	static uint32_t lost;
	for (int i = 0; i < nbp; i++) if (bp[i].a == a) return &bp[i].v;
	if (nbp == 256) return &lost;
	bp[nbp].a = a;
	bp[nbp].v = 0;
	return &bp[nbp++].v;
}

#define ARM_RESET 0x18103800u   /* the ARM core's wrapper: 1 holds it in reset */

static uint32_t bp_rd(uint32_t a)
{
	switch (a) {
	case 0x18000000: return 0x0001a962;     /* chip id 43362, package 0, rev 1 */
	case 0x18002020: return intstatus;
	case 0x18002024: return intmask;
	case 0x1800204c: return running ? 0x00040002 : 0;       /* to-host mailbox: protocol 4, ready */
	}
	return *bp_reg(a);
}

static void bp_wr(uint32_t a, uint32_t v)
{
	switch (a) {
	case 0x18002020: intstatus &= ~v; return;
	case 0x18002024: intmask = v; return;
	case ARM_RESET:
		if (!(v & 1) && !running) {
			LOG(1, "firmware %08x starts, nvram word %08x\n", le32(ram), le32(ram + RAMSIZE - 4));
			running = 1;
			rx_flush();
			rxseq = 0;
			txseq = 0xff;
			intstatus = 0x80;               /* a word in the mailbox */
			to_host(0, NULL, 0, 5 * MS);    /* the driver starts with no credit to send */
		} else if ((v & 1) && running) {
			leave();
			running = 0;
			ap_up = 0;
			nvars = 0;
			v_wsec = v_wpa_auth = v_sup_wpa = v_ap = 0;
			memset(reg, 0, sizeof reg);
			pl32(reg[20], 1);               /* infrastructure mode, as the camera's chip answers */
			memset(event_mask, 0, sizeof event_mask);
			rx_flush();
		}
		break;
	}
	*bp_reg(a) = v;
}

/* ---- functions 0 and 1 ---- */

static uint8_t cccr[0x100], fbr[2][0x100], cis[3][0x100], f1[0x20];
#define CIS(fn) (0x1000 + 0x1000 * (fn))

static void cis_init(void)
{
	/* the check over the last four address bytes the driver works out at 0x7E884E92 */
	uint8_t hi = ((mac[4] ^ mac[3]) >> 4) << 4 | ((mac[5] ^ mac[4]) & 15);
	uint8_t lo = (mac[5] & 15) ^ mac[2] >> 4;
	const uint8_t c0[] = {
		0x20, 4, 0xd0, 0x02, 0x62, 0xa9,                /* Broadcom, 43362 */
		0x21, 2, 0x0c, 0x00,
		0x22, 4, 0x00, 0x40, 0x00, 0x32,                /* 64-byte blocks, 25 MHz */
		0x80, 7, 0x19, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
		0x80, 6, 0x81, 0x00, (hi >> 7 | lo << 1) & 15, (uint8_t)(lo >> 3 | hi << 1), 0, 0,
		0xff };
	uint8_t c1[] = { 0x21, 2, 0x0c, 0, 0x22, 0x2a, 0x01, [0x05 + 13] = 0x40, 0x00, [0x05 + 0x2b] = 0xff };
	memset(cis, 0xff, sizeof cis);
	memcpy(cis[0], c0, sizeof c0);
	memcpy(cis[1], c1, sizeof c1);
	c1[0x05 + 13] = 0x00;
	c1[0x05 + 14] = 0x02;                                   /* 512 on function 2 */
	memcpy(cis[2], c1, sizeof c1);
}

static uint8_t int_pending(void)
{
	return ((intstatus & intmask) ? 2 : 0) | (running && rx_ready() ? 4 : 0);
}

static uint8_t f0_rd(uint32_t a)
{
	if (a >= CIS(0) && a < CIS(3)) return (a & 0xfff) < 0x100 ? cis[(a >> 12) - 1][a & 0xff] : 0xff;
	if (a >= 0x100 && a < 0x300) return fbr[(a >> 8) - 1][a & 0xff];
	if (a == 5) return int_pending();
	return a < 0x100 ? cccr[a] : 0;
}

static void f0_wr(uint32_t a, uint8_t v)
{
	if (a >= 0x100 && a < 0x300) fbr[(a >> 8) - 1][a & 0xff] = v;
	if (a >= 0x100) return;
	if (a == 6 && (v & 8)) { cccr[2] = cccr[3] = cccr[4] = 0; return; }
	if (a == 6) return;
	cccr[a] = v;
	if (a == 2) cccr[3] = v & 6;                            /* a function is ready as soon as it is on */
}

static uint32_t window(uint32_t a)
{
	return (uint32_t)f1[0xa] << 8 | (uint32_t)f1[0xb] << 16 | (uint32_t)f1[0xc] << 24 | (a & 0x7fff);
}

static uint8_t f1_rd(uint32_t a)
{
	if (a >= 0x10000) {
		uint8_t v = f1[a & 0x1f];
		if ((a & 0x1f) == 0x0e) v |= ((v & 0x1b) ? 0x40 : 0) | ((v & 0x12) ? 0xc0 : 0);
		if ((a & 0x1f) == 0x1f) v |= (v & 1) << 1;
		return v;
	}
	uint32_t w = window(a);
	if (w < RAMSIZE) return ram[w];
	return bp_rd(w & ~3u) >> 8 * (w & 3);
}

static void f1_wr(uint32_t a, uint8_t v)
{
	if ((a & 0x1f) == 0x0d) {                               /* frame control: abandon the frame */
		if ((v & 1) && rxpos && rxq) { frame_t *f = rxq; rxq = f->next; rxpos = 0; free(f); }
		if (v & 2) txn = 0;
		return;
	}
	f1[a & 0x1f] = v;
}

/* ---- the SDIO card, for sd.c ---- */

static struct { int fn, inc; uint32_t addr; } xf;

int wlan_present(void) { return on; }

int wlan_irq(void)
{
	return on && (cccr[4] & 1) && (int_pending() & cccr[4]);
}

/* 0: no answer, 1: `rsp`, 2: and a data phase */
int wlan_cmd(int idx, uint32_t arg, uint32_t *rsp)
{
	int fn = arg >> 28 & 7;
	uint32_t a = arg >> 9 & 0x1ffff;
	*rsp = 0;
	switch (idx) {
	case 0: return 1;
	case 5: *rsp = 0xa0ff8000; return 1;                    /* ready, two functions, no memory */
	case 3: *rsp = 0x00010000; return 1;
	case 7: *rsp = 0x1e00; return 1;
	case 52:
		if (arg >> 31) {
			if (fn == 0) f0_wr(a, arg);
			else if (a >= 0x10000) f1_wr(a, arg);
		}
		*rsp = 0x1000 | (fn == 0 ? f0_rd(a) : f1_rd(a));
		if (logon > 1) logmsg("wlan: CMD52 %s f%d %05x %02x\n", arg >> 31 ? "wr" : "rd", fn, a, arg >> 31 ? arg & 0xff : *rsp & 0xff);
		return 1;
	case 53:
		xf.fn = fn;
		xf.addr = a;
		xf.inc = arg >> 26 & 1;
		*rsp = 0x1000;
		return 2;
	}
	return 0;
}

void wlan_data(uint8_t *b, uint32_t n, int write)
{
	if (logon > 1) logmsg("wlan: CMD53 %s f%d %05x %u bytes\n", write ? "wr" : "rd", xf.fn, xf.addr, n);
	if (xf.fn == 2) {
		if (write) f2_write(b, n);
		else f2_read(b, n);
		return;
	}
	uint32_t w = window(xf.addr);
	for (uint32_t i = 0; i < n; i++, w++) {
		if (w < RAMSIZE) {
			if (write) ram[w] = b[i];
			else b[i] = ram[w];
		} else if (!(w & 3) && i + 4 <= n) {
			if (write) bp_wr(w, le32(b + i));
			else pl32(b + i, bp_rd(w));
			i += 3;
			w += 3;
		} else if (!write) b[i] = bp_rd(w & ~3u) >> 8 * (w & 3);
	}
}

/* ---- the network ---- */

static int linked;
static uint32_t guest_ip;
static uint64_t noise_at, linked_at;
static uint8_t guest_mac[6];

static void net_send(const uint8_t *f, uint32_t n)
{
	uint8_t b[4 + 1600] = { 0x20 };
	if (n > 1514 || !linked) return;
	memcpy(b + 4, f, n);
	if (n < 60) n = 60;
	if (logon > 1) logmsg("wlan: camera gets %u bytes, type %04x\n", n, be16(f + 12));
	pcap_frame(b + 4, n);
	to_host(2, b, 4 + n, MS / 2);
}

static uint32_t csum(uint32_t s, const uint8_t *p, uint32_t n)
{
	for (; n > 1; n -= 2, p += 2) s += be16(p);
	if (n) s += p[0] << 8;
	return s;
}
static uint16_t fold(uint32_t s)
{
	while (s >> 16) s = (s & 0xffff) + (s >> 16);
	return ~s;
}

/* an IPv4 packet from `src` to `dst`: the transport header and data are at
 * f + 34, with the checksum field at `ck` in them */
static void ip_send(uint8_t *f, const uint8_t *dmac, uint32_t src, uint32_t dst, int proto, uint32_t n, uint32_t ck)
{
	static uint16_t id;
	memcpy(f, dmac, 6);
	memcpy(f + 6, gwmac, 6);
	pb16(f + 12, 0x800);
	uint8_t *h = f + 14;
	memset(h, 0, 20);
	h[0] = 0x45;
	pb16(h + 2, 20 + n);
	pb16(h + 4, ++id);
	h[8] = 64;
	h[9] = proto;
	pb32(h + 12, src);
	pb32(h + 16, dst);
	pb16(h + 10, fold(csum(0, h, 20)));
	pb16(f + 34 + ck, 0);
	uint32_t s = proto == 1 ? 0 : csum(proto + n, h + 12, 8);
	pb16(f + 34 + ck, fold(csum(s, f + 34, n)));
	net_send(f, 34 + n);
}

static void arp(int op, uint32_t sip, const uint8_t *smac, uint32_t tip, const uint8_t *tmac)
{
	uint8_t f[60] = { 0 };
	memcpy(f, op == 1 ? bcast : tmac, 6);
	memcpy(f + 6, smac, 6);
	pb16(f + 12, 0x806);
	memcpy(f + 14, "\0\1\10\0\6\4\0", 7);
	f[21] = op;
	memcpy(f + 22, smac, 6);
	pb32(f + 28, sip);
	if (op == 2) memcpy(f + 32, tmac, 6);
	pb32(f + 38, tip);
	net_send(f, 60);
}

static void dhcp(const uint8_t *p, uint32_t n)
{
	int type = 0;
	uint32_t want = be32(p + 12);
	if (n < 244 || p[0] != 1) return;
	for (uint32_t o = 240; o + 1 < n && p[o] != 255; o += p[o] ? 2 + p[o + 1] : 1) {
		if (p[o] == 53) type = p[o + 2];
		if (p[o] == 50 && o + 6 <= n) want = be32(p + o + 2);
	}
	LOG(1, "DHCP message %d, asks for %u.%u.%u.%u\n", type, want >> 24, want >> 16 & 255, want >> 8 & 255, want & 255);
	if (!dhcp_on || emu_ns < linked_at + (dhcp_on > 1 ? dhcp_on * 1000 * MS : 0) || (type != 1 && type != 3)) return;
	int reply = type == 1 ? 2 : want == LEASE ? 5 : 6;
	uint8_t f[34 + 8 + 300] = { 0 }, *u = f + 34, *d = u + 8, *o = d + 240;
	pb16(u, 67);
	pb16(u + 2, 68);
	pb16(u + 4, 308);
	d[0] = 2; d[1] = 1; d[2] = 6;
	memcpy(d + 4, p + 4, 8);                                /* xid, secs, flags */
	if (reply != 6) pb32(d + 16, LEASE);
	pb32(d + 20, GW);
	memcpy(d + 28, p + 28, 16);
	pb32(d + 236, 0x63825363);
	*o++ = 53; *o++ = 1; *o++ = reply;
	*o++ = 54; *o++ = 4; pb32(o, GW); o += 4;
	if (reply != 6) {
		*o++ = 51; *o++ = 4; pb32(o, 3600); o += 4;
		*o++ = 1; *o++ = 4; pb32(o, 0xffffff00); o += 4;
		*o++ = 3; *o++ = 4; pb32(o, GW); o += 4;
		*o++ = 6; *o++ = 4; pb32(o, GW); o += 4;
	}
	*o = 255;
	LOG(1, "DHCP answer %d\n", reply);
	int bc = (p[10] & 0x80) || !be32(p + 12);
	ip_send(f, bc ? bcast : p + 28, GW, bc ? 0xffffffffu : LEASE, 17, 308, 6);
}

/* every name is the gateway */
static uint32_t dns(uint8_t *a, const uint8_t *q, uint32_t n)
{
	uint32_t o = 12;
	if (n < 17) return 0;
	while (o < n && q[o]) o += q[o] + 1;
	o += 5;
	if (o > n || o > 400) return 0;
	int is_a = be16(q + o - 4) == 1;
	memcpy(a, q, o);
	pb16(a + 2, 0x8180);
	pb16(a + 6, is_a);
	pb32(a + 8, 0);
	if (is_a) {
		memcpy(a + o, "\xc0\x0c\0\1\0\1\0\0\0\x3c\0\4", 12);
		pb32(a + o + 12, GW);
		o += 16;
	}
	return o;
}

/* TCP. The camera opens every connection; frames between here and it are
 * neither lost nor reordered, so only its window and a coarse resend timer
 * are needed. */
#define MSS 1460
static struct tcp {
	int used, fd;                   /* fd -1: the name server */
	int est, fin_in, fin_out, eof;
	uint32_t dip, rcv, una, nxt, wnd;
	uint16_t sport, dport;
	uint64_t resend;
	uint32_t have, total;           /* bytes in buf from una on; ever sent */
	uint8_t buf[32768];
} conns[8];

static void tcp_seg(struct tcp *c, int flags, uint32_t seq, const uint8_t *d, uint32_t n)
{
	uint8_t f[34 + 24 + MSS] = { 0 }, *t = f + 34;
	uint32_t h = flags & 2 ? 24 : 20;
	pb16(t, c->dport);
	pb16(t + 2, c->sport);
	pb32(t + 4, seq);
	pb32(t + 8, c->rcv);
	t[12] = h << 2;
	t[13] = flags;
	pb16(t + 14, 16384);
	if (flags & 2) memcpy(t + 20, "\2\4\5\xb4", 4);
	if (n) memcpy(t + h, d, n);
	ip_send(f, guest_mac, c->dip, guest_ip, 6, h + n, 16);
}

static void tcp_free(struct tcp *c)
{
	LOG(1, "TCP port %u closed after %u bytes to the camera\n", c->dport, c->total);
	if (c->fd >= 0) close(c->fd);
	c->used = 0;
}

static void tcp_push(struct tcp *c)
{
	while (!c->fin_out) {
		uint32_t sent = c->nxt - c->una, n = c->have - sent;
		if (!n || sent >= c->wnd) break;
		if (n > c->wnd - sent) n = c->wnd - sent;
		if (n > MSS) n = MSS;
		tcp_seg(c, 0x18, c->nxt, c->buf + sent, n);
		c->nxt += n;
		c->total += n;
		c->resend = emu_ns + 1000 * MS;
	}
	if (c->eof && !c->fin_out && c->nxt - c->una == c->have) {
		tcp_seg(c, 0x11, c->nxt++, NULL, 0);
		c->fin_out = 1;
		c->resend = emu_ns + 1000 * MS;
	}
}

static void tcp_in(uint32_t dip, const uint8_t *t, uint32_t n)
{
	struct tcp *c = NULL;
	uint32_t h = (t[12] >> 4) * 4, seq = be32(t + 4), ack = be32(t + 8);
	int fl = t[13];
	if (n < 20 || h < 20 || h > n) return;
	const uint8_t *d = t + h;
	n -= h;
	for (int i = 0; i < 8; i++)
		if (conns[i].used && conns[i].sport == be16(t) && conns[i].dport == be16(t + 2) && conns[i].dip == dip) c = &conns[i];
	if (fl & 4) { if (c) tcp_free(c); return; }
	if ((fl & 2) && !c) {
		for (int i = 0; i < 8 && !c; i++) if (!conns[i].used) c = &conns[i];
		if (!c) return;
		memset(c, 0, sizeof *c);
		c->used = 1;
		c->fd = -1;
		c->dip = dip;
		c->sport = be16(t);
		c->dport = be16(t + 2);
		c->rcv = seq + 1;
		c->una = c->nxt = 0x10000;
		c->wnd = be16(t + 14);
		int ok = c->dport == 53;
		if (!ok && dip == GW) {
			struct sockaddr_in sa = { .sin_family = AF_INET, .sin_port = htons(c->dport), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
			c->fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
			ok = !connect(c->fd, (void *)&sa, sizeof sa);
			if (ok) fcntl(c->fd, F_SETFL, O_NONBLOCK);
		}
		LOG(1, "TCP %u.%u.%u.%u port %u: %s\n", dip >> 24, dip >> 16 & 255, dip >> 8 & 255, dip & 255, c->dport,
		    !ok ? "refused" : c->fd < 0 ? "name server" : "to 127.0.0.1");
		if (!ok) { tcp_seg(c, 0x14, 0, NULL, 0); tcp_free(c); return; }
		tcp_seg(c, 0x12, c->nxt++, NULL, 0);
		return;
	}
	if (!c) return;
	if (fl & 2) { tcp_seg(c, 0x12, c->una, NULL, 0); return; }
	c->wnd = be16(t + 14);
	if (fl & 16) {
		uint32_t a = ack - c->una;
		if (a && a <= c->nxt - c->una) {
			if (!c->est) { c->est = 1; a--; c->una++; }
			if (a > c->have) { c->fin_out = 2; a = c->have; c->una++; }
			memmove(c->buf, c->buf + a, c->have - a);
			c->have -= a;
			c->una += a;
			c->resend = emu_ns + 1000 * MS;
		}
	}
	if (seq != c->rcv) { if (n || (fl & 1)) tcp_seg(c, 0x10, c->nxt, NULL, 0); return; }
	uint32_t took = 0;
	if (n && c->fd < 0) {
		if (n > 2) { uint32_t k = dns(c->buf + c->have + 2, d + 2, n - 2); if (k) { pb16(c->buf + c->have, k); c->have += k + 2; } }
		took = n;
	} else if (n) {
		ssize_t k = send(c->fd, d, n, MSG_NOSIGNAL);
		if (k < 0 && errno != EAGAIN) { tcp_seg(c, 0x14, c->nxt, NULL, 0); tcp_free(c); return; }
		took = k < 0 ? 0 : k;                           /* what is not acknowledged comes again */
	}
	c->rcv += took;
	if ((fl & 1) && took == n && !c->fin_in) {
		c->rcv++;
		c->fin_in = 1;
		if (c->fd >= 0) shutdown(c->fd, SHUT_WR);
		else c->eof = 1;
	}
	if (n || (fl & 1)) tcp_seg(c, 0x10, c->nxt, NULL, 0);
	tcp_push(c);
	if (c->fin_in && c->fin_out == 2) tcp_free(c);
}

static void tcp_poll(void)
{
	for (int i = 0; i < 8; i++) {
		struct tcp *c = &conns[i];
		if (!c->used) continue;
		if (c->fd >= 0 && !c->eof && c->have < sizeof c->buf) {
			ssize_t k = recv(c->fd, c->buf + c->have, sizeof c->buf - c->have, 0);
			if (k > 0) c->have += k;
			else if (!k || errno != EAGAIN) c->eof = 1;
		}
		if (c->est && c->nxt != c->una && emu_ns >= c->resend) {
			c->nxt = c->una;
			if (c->fin_out == 1) c->fin_out = 0;
		}
		if (c->est) tcp_push(c);
	}
}

static void net_from_guest(const uint8_t *f, uint32_t n)
{
	memcpy(guest_mac, f + 6, 6);
	if (be16(f + 12) == 0x806 && n >= 42) {
		if (f[21] == 1 && be32(f + 38) == GW) arp(2, GW, gwmac, be32(f + 28), f + 22);
		return;
	}
	const uint8_t *h = f + 14;
	if (be16(f + 12) != 0x800 || n < 34 || (h[0] & 15) != 5 || be16(h + 2) > n - 14) return;
	uint32_t src = be32(h + 12), dst = be32(h + 16), k = be16(h + 2) - 20;
	const uint8_t *p = h + 20;
	if (h[9] == 17 && k >= 8) {
		if (be16(p + 2) == 67) { dhcp(p + 8, k - 8); return; }
		if (be16(p + 2) == 53) {
			uint8_t r[34 + 8 + 420], *u = r + 34;
			uint32_t m = dns(u + 8, p + 8, k - 8);
			if (!m) return;
			pb16(u, 53);
			memcpy(u + 2, p, 2);
			pb16(u + 4, 8 + m);
			ip_send(r, f + 6, dst, src, 17, 8 + m, 6);
		}
	} else if (h[9] == 6 && k >= 20) {
		guest_ip = src;
		tcp_in(dst, p, k);
	} else if (h[9] == 1 && dst == GW && k >= 8 && k <= 1400 && p[0] == 8) {
		uint8_t r[34 + 1400];
		memcpy(r + 34, p, k);
		r[34] = 0;
		ip_send(r, f + 6, GW, src, 1, k, 2);
	}
}

static void net_link(int up)
{
	linked = up;
	linked_at = emu_ns;
	noise_at = emu_ns + 100 * MS;
	if (!up)
		for (int i = 0; i < 8; i++) if (conns[i].used) tcp_free(&conns[i]);
}

/* ---- time ---- */

static int conns_open(void)
{
	for (int i = 0; i < 8; i++) if (conns[i].used && conns[i].fd >= 0) return 1;
	return 0;
}

/* while the other end of a connection is a program on this computer, let it
 * have the time the camera thinks has passed */
static void pace(void)
{
	static uint64_t v0, r0;
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	uint64_t r = ts.tv_sec * 1000000000ull + ts.tv_nsec;
	if (!conns_open()) { v0 = 0; return; }
	if (!v0 || r - r0 > emu_ns - v0) { v0 = emu_ns; r0 = r; return; }
	uint64_t ahead = (emu_ns - v0) - (r - r0);
	if (ahead < 2 * MS) return;
	struct pollfd p[8];
	int n = 0;
	for (int i = 0; i < 8; i++)
		if (conns[i].used && conns[i].fd >= 0 && !conns[i].eof) p[n++] = (struct pollfd){ conns[i].fd, POLLIN, 0 };
	poll(p, n, ahead / MS);
}

static uint64_t poll_at;

void wlan_tick(void)
{
	if (!on || !running) return;
	if (rx_ready() && !rxpos) intstatus |= 0x40;            /* a frame is waiting */
	if (kick_at && emu_ns >= kick_at) {
		uint8_t b[6];
		memcpy(b, joined->bssid, 6);
		leave();
		event(E_DEAUTH_IND, 0, 0, 15, b, 0);            /* 4-way handshake timeout */
		event(E_LINK, 0, 0, 0, b, 0);
	}
	if (linked && noise_ms && emu_ns >= noise_at) {
		static const uint8_t other[6] = { 0x02, 0x45, 0x4d, 0, 0, 9 };
		noise_at = emu_ns + noise_ms * MS;
		arp(1, LAN + 9, other, LAN + 77, NULL);
	}
	if (linked && emu_ns >= poll_at) {
		poll_at = emu_ns + MS;
		tcp_poll();
		pace();
	}
	sd_card_irq();
}

uint64_t wlan_next_event(void)
{
	uint64_t t = UINT64_MAX;
	if (!on || !running) return t;
	if (rxq && rxq->at > emu_ns) t = rxq->at;
	if (kick_at && kick_at < t) t = kick_at;
	if (linked && noise_ms && noise_at < t) t = noise_at;
	for (int i = 0; linked && i < 8; i++) if (conns[i].used && poll_at < t) t = poll_at;
	return t;
}

void wlan_init(void)
{
	const char *e = getenv("EMU_WLAN");
	if (!e || !*e || !strcmp(e, "0")) return;
	on = 1;
	char s[512];
	snprintf(s, sizeof s, "%s", strcmp(e, "1") ? e : "emunet");
	for (char *save, *p = strtok_r(s, ",", &save); p && naps < 8; p = strtok_r(NULL, ",", &save), naps++) {
		struct ap *a = &aps[naps];
		char *k = strchr(p, ':');
		if (k) { *k++ = 0; snprintf(a->psk, sizeof a->psk, "%s", k); }
		snprintf(a->ssid, sizeof a->ssid, "%s", p);
		memcpy(a->bssid, gwmac, 6);
		a->bssid[4] = naps + 1;
		a->chan = 1 + 5 * naps % 11;
		a->rssi = -45 - 6 * naps;
		logmsg("wlan: %s%s\n", a->ssid, k ? " (WPA2)" : "");
	}
	if ((e = getenv("EMU_WLAN_LOG"))) logon = atoi(e) ? atoi(e) : 1;
	if ((e = getenv("EMU_WLAN_NOISE"))) noise_ms = atoi(e);
	if ((e = getenv("EMU_WLAN_DHCP"))) dhcp_on = atoi(e);
	if ((e = getenv("EMU_WLAN_PCAP")) && (pcap = fopen(e, "wb"))) {
		static const uint32_t h[6] = { 0xa1b2c3d4, 0x00040002, 0, 0, 65535, 1 };
		fwrite(h, 4, 6, pcap);
	}
	cccr[0] = 0x32;                                         /* SDIO 1.2 */
	cccr[1] = 2;
	cccr[8] = 0x02;                                         /* multi-block, high-speed card */
	cccr[0xa] = CIS(0) >> 8;
	for (int i = 0; i < 2; i++) fbr[i][0xa] = CIS(i + 1) >> 8;
	cis_init();
	*bp_reg(ARM_RESET) = 1;
}
