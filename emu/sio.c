/* Serial controllers (SIO), six channels with one register layout; the
 * firmware's channel table is at 0x7DA65D5C (0x60 per channel):
 *   ch0 0x98200000  ch1 0x98300000 (Alex sub-CPU)  ch2 0x98500000
 *   ch3 0x98600000  ch4 0x98400000 (UART)  ch5 0x98700000 (debug console)
 * Registers: +0x04 interrupt status (write 1 clears), +0x08 RX data,
 * +0x0C RX count, +0x10 interrupt enable, +0x14 TX control (bit 7 enable,
 * bit 16 reads TX empty), +0x18 TX data, +0x1C TX free (FIFO depth when
 * empty: 16, ch4 64, table at 0x60001514), +0x28 RX control (bit 7 enable,
 * bit 16 reads data ready), +0x44 bit 15 TX busy, +0x50 clear (0x100 TX,
 * 0x200 RX) / error status. IRQs per channel (table 0x7DA65F9C/0x7DA6602C):
 * RX 66 68 70 73 78 76, TX 67 69 71 74 79 77.
 *
 * Transfers complete at once. Each TX byte goes to the channel's peer, which
 * may answer with an RX byte (the Alex link is full duplex, one byte back per
 * byte sent). */
#include "emu.h"
#include "models.h"

#define NCH 6
static const uint32_t base[NCH] = { 0x98200000, 0x98300000, 0x98500000, 0x98600000, 0x98400000, 0x98700000 };
static const int irq_rx[NCH] = { 66, 68, 70, 73, 78, 76 }, irq_tx[NCH] = { 67, 69, 71, 74, 79, 77 };
static const int depth[NCH] = { 16, 16, 16, 16, 64, 16 };

/* ---- I2C mode (ch2, ch3: +0x00 = 0x2007). +0x84 slave address (8-bit
 * form), +0x8C byte to send (the first after idle also sends the address;
 * a dummy write clocks in a read byte), +0x88 byte received, +0x94 bit 1
 * byte done (acknowledged by writing it back with bit 0 set), +0x90 bit 0
 * NACK next read, bit 5 STOP, bits 1/2/4 interrupt enables; done raises the
 * port's third IRQ (72, 75).
 * Handlers: 0x7D9E8851 (send), 0x7D9E8BD2 (receive), polled 0x7D9E7D1F.
 * Devices are register files: the first byte written after the address
 * selects a register, later bytes write and reads return, auto-incrementing. */
static const int irq_i2c[NCH] = { -1, -1, 72, 75, -1, -1 };
typedef struct { int addr; uint8_t reg[256]; uint8_t ptr; const char *name; } i2cdev_t;
static i2cdev_t i2cdevs[] = {
	{ 0x47, {0}, 0, "power IC (PWRIC, ch3)" },
};
static struct { i2cdev_t *dev; int active, reading, first, done; } i2c[NCH];

static i2cdev_t *i2c_find(int addr)
{
	for (size_t i = 0; i < sizeof i2cdevs / sizeof *i2cdevs; i++)
		if (i2cdevs[i].addr == addr) return &i2cdevs[i];
	return NULL;
}

static int sio_log = -1; /* EMU_SIO_LOG=ch: log that channel's register traffic */

static struct {
	uint32_t reg[0x40];   /* +0x00..+0xFC; ch2/3 use +0x80..+0x94 too */
	uint8_t rx[256];
	int rxn;
	int txn;      /* bytes written since TX was last enabled */
	int bol;
} ch[NCH];

/* ---- Alex: the sub-CPU on ch1, a byte-for-byte full-duplex link. Commands
 * are 5-byte frames {cmd, lo, hi, x, 0xA0}; every reply is {0x20, cmd, lo,
 * hi, 0} (expected replies at 0x6000115D…, compared by 0x7D9DB036). A command
 * with bit 7 set writes {lo, hi} to register cmd & 0x7F and replies with
 * zeros; a command without it reads that register (e5 40 01 then 65 gives
 * 20 65 40 01, 0x7D9DAE05). 0x66 / 0x67 read the low / high half of the
 * 32-bit word sum of the program last downloaded through the engine below
 * (0x7D9DAC41 computes the same sum and expects it back). ---- */
static int alex_pos;
static uint8_t alex_cmd;
static uint16_t alex_reg[0x80];
static uint32_t alex_sum;

static int alex_byte(uint8_t tx)
{
	int pos = alex_pos;
	alex_pos = (alex_pos + 1) % 5;
	if (pos == 0 && getenv("EMU_ALEX_LOG")) logmsg("alex: cmd %02x (pc %08x)\n", tx, PC);
	switch (pos) {
	case 0: alex_cmd = tx; return 0x20;
	case 1:
		if (alex_cmd & 0x80) alex_reg[alex_cmd & 0x7f] = (alex_reg[alex_cmd & 0x7f] & 0xff00) | tx;
		return alex_cmd;
	case 2: case 3: {
		if (alex_cmd & 0x80) {
			if (pos == 2) alex_reg[alex_cmd & 0x7f] = (alex_reg[alex_cmd & 0x7f] & 0xff) | tx << 8;
			return 0;
		}
		uint16_t v = alex_cmd == 0x66 ? alex_sum : alex_cmd == 0x67 ? alex_sum >> 16 : alex_reg[alex_cmd];
		return pos == 2 ? v & 0xff : v >> 8;
	}
	}
	return 0;
}

/* Program download engine at 0x9BF00000 (0x7D9DB15C): +0x34 buffer, +0x3C
 * length, +0x30 bit 2 starts; +0x44 bit 4 then bit 5 report done. The
 * transfer is instant; the model keeps the word sum Alex reports. */
static uint32_t dl[0x40];

static uint32_t dl_rd(void *ctx, uint32_t off, int size)
{
	(void)ctx; (void)size;
	if (off == 0x44) return dl[off / 4] | 0x30;
	return off < sizeof dl ? dl[off / 4] : 0;
}

static void dl_wr(void *ctx, uint32_t off, uint32_t v, int size)
{
	(void)ctx; (void)size;
	if (off >= sizeof dl) return;
	uint32_t old = dl[off / 4];
	dl[off / 4] = v;
	if (off == 0x30 && (v & 4) && !(old & 4)) {
		uint32_t buf = dl[0x34 / 4], len = dl[0x3c / 4], sum = 0;
		for (uint32_t i = 0; i + 4 <= len; i += 4) {
			uint32_t w = mem_rd(buf + i, 4);
			sum += __builtin_bswap32(w);
		}
		alex_sum = sum;
		if (getenv("EMU_SIO_LOG")) logmsg("alex: program %x bytes at %08x, sum %08x\n", len, buf, alex_sum);
	}
}

void alex_frame_reset(void) { alex_pos = 0; }

/* Handshake lines: the main CPU raises GPIO 0xB6 to request a transfer and
 * Alex answers on GPIO 0x9D. Boot (0x7D9DB077) polls 0x9D high before each
 * 5-byte frame. The body-controller link that runs after boot (bc_ssc_low
 * 0x7DAD1F81) waits for 0x9D low, raises 0xB6, waits for the rising edge,
 * then moves chunks of {len, len bytes} (len <= 63): after each chunk Alex
 * pulses 0x9D low (the falling edge completes the chunk) and high again when
 * ready for the next. A reply is read the same way, Alex sending the length
 * byte first; the last chunk is followed by 0xB6 low.
 *
 * The model follows the request after ALEX_LAT ns. A session whose first byte
 * is below 0x40 is the bc link (boot commands are 0x6x or have bit 7 set).
 * A TX chunk shorter than 63 bytes ends the command; the next chunk is the
 * reply, whose length the model takes from the firmware's own expected count
 * (0x606C6114) since the command table is not decoded yet; the reply is
 * zeros. */
#define ALEX_LAT 200000 /* answer to a request: slower than the firmware takes to arm the edge interrupt */
#define ALEX_BUSY 200000 /* the low pulse after a chunk: longer than the firmware takes to re-arm */
#define BC_RXLEN (fw->bc_rxlen)
static int alex_req, alex_rdy, alex_rdy_next;
/* IS unit request line (GPIO 0xA3, handler 0x7DAD1A38): the unit raises it
 * when it has something for the body, which then reads it. */
static uint64_t bc_rq_due;
static uint64_t alex_rdy_due;
static struct { int on, rx, len, pos; uint8_t buf[64]; uint8_t cmd, notify; } bc;

static void alex_rdy_at(int level, uint64_t delay)
{
	alex_rdy_next = level;
	alex_rdy_due = emu_ns + delay;
}

void alex_request(int level)
{
	alex_req = level;
	if (level) { alex_pos = 0; bc.on = -1; bc.rx = 0; bc.pos = 0; }
	alex_rdy_at(level, ALEX_LAT);
}

static void alex_tick(void)
{
	if (bc_rq_due && emu_ns >= bc_rq_due) {
		bc_rq_due = 0;
		gpio_set(fw->bc_rq, 1);
	}
	if (alex_rdy_due && emu_ns >= alex_rdy_due) {
		alex_rdy_due = 0;
		alex_rdy = alex_rdy_next;
		gpio_set(fw->alex_rdy, alex_rdy);
		/* end of a chunk's low pulse: ready again while the request holds */
		if (!alex_rdy && alex_req && bc.on == 1) alex_rdy_at(1, ALEX_BUSY);
	}
}

static void bc_chunk_done(void)
{
	if (getenv("EMU_ALEX_LOG")) {
		logmsg("bc %s", bc.rx ? "rx" : "tx");
		for (int i = 0; i < bc.pos; i++) logmsg(" %02x", bc.buf[i]);
		logmsg("\n");
	}
	if (!bc.rx && bc.pos >= 2) {
		bc.cmd = bc.buf[1];
		/* the commands whose request record is completed by a notify with
		 * their own code (0x7DAD1D1E): 0x05 at start-up, 0x19 before a
		 * capture's exposure, 0x17 after it */
		if (bc.cmd == 0x05 || bc.cmd == 0x19 || bc.cmd == 0x17) { bc.notify = bc.cmd; bc_rq_due = emu_ns + 1000000; }
	}
	if (bc.rx) gpio_set(fw->bc_rq, 0);
	if (!bc.rx && bc.len < 63) bc.rx = 1;
	else if (bc.rx && bc.len < 63) bc.rx = 0;
	bc.pos = 0;
	alex_rdy_at(0, ALEX_LAT / 2);
}

static int bc_byte(uint8_t tx)
{
	if (bc.on < 0) bc.on = tx < 0x40;
	if (!bc.on) return alex_byte(tx);
	int out = 0;
	if (bc.pos == 0) bc.len = bc.rx ? (int)mem_rd(BC_RXLEN, 4) : tx;
	if (bc.len > 63) bc.len = 63;
	if (bc.rx) out = bc.pos == 0 ? bc.len : (bc.cmd == 0x21 && bc.pos == 1) ? bc.notify : 0;
	if (bc.pos < 64) bc.buf[bc.pos] = bc.rx ? out : tx;
	if (++bc.pos == bc.len + 1) bc_chunk_done();
	return out;
}

/* ---- Image-stabiliser board ("stbd", driver 0x7DB7Exxx-0x7DB81xxx) on ch0,
 * a UART. Commands are {0x55, cmd, data…, sum}; replies have a fixed length
 * per command (the driver's request records, e.g. 0x7DB801FB): a 1-byte
 * reply is the ACK 0x5A (checked by 0x7DB7F02C), a longer one is data bytes
 * and a last byte (cmd + Σdata) & 0xFF (0x7DB80AE4 for 0x82). The board
 * answers STBD_GAP ns after the last command byte, later than the driver's
 * reply timer is armed. The link is one wire, so every byte sent is also
 * received, a byte time later (STBD_BYTE): the driver's TX-done callback
 * (0x7DB7F1A2) must run before the echo's RX callback (0x7DB7F257). The
 * model's data bytes are zeros. */
#define STBD_GAP 200000
#define STBD_BYTE 20000   /* echo latency, about a byte time on the wire */
static struct { uint8_t f[64]; int n; uint64_t due; uint8_t echo[64]; int nec; uint64_t echo_due; } stbd;

static int stbd_rxlen(uint8_t cmd)
{
	switch (cmd) {
	case 0x82: return 9;
	case 0x81: return 4;
	case 0x89: return 2;
	default: return 1;
	}
}

static void stbd_byte(uint8_t b)
{
	if (stbd.nec < (int)sizeof stbd.echo) stbd.echo[stbd.nec++] = b;
	if (!stbd.echo_due) stbd.echo_due = emu_ns + STBD_BYTE;
	if (stbd.n == 0 && b != 0x55) return;   /* wake-up bytes */
	if (stbd.n < (int)sizeof stbd.f) stbd.f[stbd.n++] = b;
	stbd.due = emu_ns + STBD_GAP;
}

static void stbd_tick(void)
{
	if (stbd.echo_due && emu_ns >= stbd.echo_due) {
		for (int i = 0; i < stbd.nec; i++) sio_rx_push(0, stbd.echo[i]);
		stbd.nec = 0;
		stbd.echo_due = 0;
	}
	if (!stbd.due || emu_ns < stbd.due) return;
	stbd.due = 0;
	if (stbd.n >= 2) {
		uint8_t cmd = stbd.f[1];
		int len = stbd_rxlen(cmd);
		if (getenv("EMU_ALEX_LOG")) {
			logmsg("stbd cmd");
			for (int i = 0; i < stbd.n; i++) logmsg(" %02x", stbd.f[i]);
			logmsg(" -> %d bytes\n", len);
		}
		if (len == 1) sio_rx_push(0, 0x5a);
		else {
			for (int i = 0; i < len - 1; i++) sio_rx_push(0, 0);
			sio_rx_push(0, cmd);
		}
	}
	stbd.n = 0;
}

static int peer(int c, uint8_t b)
{
	if (c == 0) { stbd_byte(b); return -1; }  /* the echo comes from stbd_tick */
	if (c == 4 || c == 5) { /* console */
		if (b == '\r') return -1;
		if (ch[c].bol) printf("[uart%d] ", c == 5 ? 0 : 1);
		putchar(b);
		ch[c].bol = b == '\n';
		fflush(stdout);
		return -1;
	}
	if (c == 1) return bc_byte(b);
	/* ch0-3 are clocked links: a byte comes back for every byte sent even
	 * with nothing modelled on the other end (the eye sensor on ch3 waits
	 * for its reply before boot continues) */
	if (getenv("EMU_SIO_LOG")) logmsg("sio%d tx %02x (no peer)\n", c, b);
	return 0x00;
}

static void sio_irq(int c)
{
	uint32_t *r = ch[c].reg;
	if (irq_i2c[c] >= 0) irq_set(irq_i2c[c], i2c[c].done && (r[0x90 / 4] & 0x16));
	/* UARTs (ch4, ch5) interrupt for an empty FIFO as soon as TX is enabled;
	 * the other ports interrupt when a transfer completes, so a driver that
	 * enables TX before filling the FIFO is not interrupted before it has
	 * written anything */
	irq_set(irq_tx[c], (r[0x14 / 4] & 0x80) && (c >= 4 || ch[c].txn > 0));
	irq_set(irq_rx[c], (r[0x28 / 4] & 0x80) && ch[c].rxn > 0);
}

void sio_rx_push(int c, uint8_t b)
{
	if (ch[c].rxn < (int)sizeof ch[c].rx) ch[c].rx[ch[c].rxn++] = b;
	sio_irq(c);
}

static void i2c_op(int c, uint32_t off, uint32_t v)
{
	uint32_t *r = ch[c].reg;
	if (off == 0x94) {
		if (v & 1) i2c[c].done = 0;
	} else if (off == 0x8c) {
		if (!i2c[c].active) { /* address phase */
			int a = r[0x84 / 4] & 0xff;
			i2c[c].active = 1;
			i2c[c].dev = i2c_find(a >> 1);
			i2c[c].reading = a & 1;
			i2c[c].first = 1;
			if (!i2c[c].dev && sio_log == c) logmsg("i2c%d: no device at %02x\n", c, a >> 1);
		}
		i2cdev_t *d = i2c[c].dev;
		if (i2c[c].reading) {
			r[0x88 / 4] = d ? d->reg[d->ptr++] : 0xff;
		} else if (d) {
			if (i2c[c].first) d->ptr = v;
			else d->reg[d->ptr++] = v;
		}
		if (sio_log == c) logmsg("i2c%d %s %02x %s\n", c, i2c[c].reading ? "rd" : "wr",
		                         i2c[c].reading ? r[0x88 / 4] : v & 0xff, d ? d->name : "(none)");
		i2c[c].first = 0;
		i2c[c].done = 1;
	} else if (off == 0x90 && (v & 0x20)) {
		i2c[c].active = 0; /* stop */
	}
}

static uint32_t sio_rd(void *ctx, uint32_t off, int size)
{
	(void)size;
	int c = (int)(uintptr_t)ctx;
	uint32_t *r = ch[c].reg;
	if (sio_log == c) logmsg("sio%d rd %02x (pc %08x)\n", c, off, PC);
	switch (off) {
	case 0x08: {
		uint32_t v = ch[c].rxn ? ch[c].rx[0] : 0;
		if (ch[c].rxn) memmove(ch[c].rx, ch[c].rx + 1, --ch[c].rxn);
		sio_irq(c);
		return v;
	}
	case 0x0c: return ch[c].rxn;
	case 0x14: return r[off / 4] | 0x10000;
	case 0x1c: return depth[c];
	case 0x28: return r[off / 4] | (ch[c].rxn ? 0x10000 : 0);
	case 0x44: return r[off / 4] & ~0x8000u;
	case 0x94: return (r[off / 4] & ~2u) | (i2c[c].done ? 2 : 0);
	case 0x50: return 0;
	}
	return off < sizeof ch[c].reg ? r[off / 4] : 0;
}

static void sio_wr(void *ctx, uint32_t off, uint32_t v, int size)
{
	(void)size;
	int c = (int)(uintptr_t)ctx;
	uint32_t *r = ch[c].reg;
	if (sio_log == c) logmsg("sio%d wr %02x = %x (pc %08x)\n", c, off, v, PC);
	switch (off) {
	case 0x04: r[off / 4] &= ~v; break;
	case 0x18: { ch[c].txn++; int b = peer(c, v & 0xff); if (b >= 0) sio_rx_push(c, b); break; }
	case 0x14: if ((v & 0x80) && !(r[off / 4] & 0x80)) ch[c].txn = 0; r[off / 4] = v; break;
	case 0x50: if (v & 0x200) ch[c].rxn = 0; break;
	case 0x8c: case 0x94: case 0x90:
		r[off / 4] = v;
		if (irq_i2c[c] >= 0) i2c_op(c, off, v);
		break;
	default: if (off < sizeof ch[c].reg) r[off / 4] = v;
	}
	sio_irq(c);
}

/* -i FILE: console input, lines "<virtual seconds> [u1:]<text>", typed
 * into the debug shell's UART (ch5; "u1:" picks ch4) when that time is
 * reached, followed by CR */
static struct { uint64_t at; char *text; int ch; } script[256];
static int nscript, next_script;

void sio_script(const char *path)
{
	FILE *f = fopen(path, "r");
	char line[512];
	if (!f) { perror(path); exit(1); }
	while (nscript < 256 && fgets(line, sizeof line, f)) {
		char *e;
		double t = strtod(line, &e);
		if (e == line) continue;
		while (*e == ' ') e++;
		e[strcspn(e, "\n")] = 0;
		script[nscript].at = (uint64_t)(t * 1e9);
		script[nscript].ch = 5;
		if (!strncmp(e, "u1:", 3)) { script[nscript].ch = 4; e += 3; }
		script[nscript++].text = strdup(e);
	}
	fclose(f);
}

void sio_tick(void)
{
	alex_tick();
	stbd_tick();
	while (next_script < nscript && emu_ns >= script[next_script].at) {
		int c = script[next_script].ch;
		const char *text = script[next_script].text;
		logmsg("[console ch%d] %s\n", c, text);
		/* "!key CODE": press a key `app key` has no name for (shutter
		 * release …): it types `app key o` and the OK code is swapped */
		/* "!pwr +N" / "!pwr -N": hold / release power input N */
		if (!strncmp(text, "!pwr ", 5)) {
			int bit = 1 << atoi(text + 6);
			soc_set_pwrheld(text[5] == '+' ? soc_get_pwrheld() | bit : soc_get_pwrheld() & ~bit);
			next_script++;
			continue;
		}
		/* "!pin PIN=LEVEL" (hex pin): drive a GPIO input, e.g. the shutter
		 * button's second stage, "!pin 3d=0" down and "!pin 3d=1" up */
		if (!strncmp(text, "!pin ", 5)) {
			char *q;
			int p = (int)strtol(text + 5, &q, 16);
			if (*q == '=') gpio_set(p, atoi(q + 1));
			next_script++;
			continue;
		}
		/* "!ring N" / "!zoom N": the simulated lens's rings (lens.c) */
		if (!strncmp(text, "!ring ", 6) || !strncmp(text, "!zoom ", 6)) {
			(text[1] == 'r' ? lens_ring : lens_zoom)(atoi(text + 6));
			next_script++;
			continue;
		}
		if (!strncmp(text, "!post ", 6)) {
			hle_post_override(strtoul(text + 6, NULL, 16));
			text = "app key o";
		}
		if (!strncmp(text, "!sdk ", 5)) {
			char *e;
			uint32_t a = strtoul(text + 5, &e, 16), b = strtoul(e, NULL, 16);
			hle_sdk_override(a, b);
			text = "app key o";
		}
		if (!strncmp(text, "!key ", 5)) {
			hle_key_override(strtoul(text + 5, NULL, 16));
			text = "app key o";
		}
		for (const char *p = text; *p; p++) sio_rx_push(c, *p);
		sio_rx_push(c, '\r');
		next_script++;
	}
}

uint64_t sio_next_event(void)
{
	uint64_t t = next_script < nscript ? script[next_script].at : UINT64_MAX;
	if (alex_rdy_due && alex_rdy_due < t) t = alex_rdy_due;
	if (bc_rq_due && bc_rq_due < t) t = bc_rq_due;
	if (stbd.echo_due && stbd.echo_due < t) t = stbd.echo_due;
	return stbd.due && stbd.due < t ? stbd.due : t;
}

void sio_init(void)
{
	if (getenv("EMU_SIO_LOG")) sio_log = atoi(getenv("EMU_SIO_LOG"));
	mem_map_io(&(mmio_t){ "alex-dl", 0x9BF00000, 0x1000, dl_rd, dl_wr, NULL });
	for (int c = 0; c < NCH; c++) {
		ch[c].bol = 1;
		mem_map_io(&(mmio_t){ "sio", base[c], 0x1000, sio_rd, sio_wr, (void *)(uintptr_t)c });
	}
}

/* type a line on the debug console now (the emulator's window keys) */
void sio_type(const char *text)
{
	logmsg("[console ch5] %s\n", text);
	for (const char *p = text; *p; p++) sio_rx_push(5, *p);
	sio_rx_push(5, '\r');
}
