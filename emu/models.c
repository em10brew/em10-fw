#include "models.h"
#include <stdio.h>
#include <stdlib.h>

#define N(a) (int)(sizeof (a) / sizeof *(a))

/* Boot loader hand-off block, as the camera's loader leaves it (SYSDUMP Info,
 * test 26): flash areas {size, dram, flash, 0} in pairs, primary then copy:
 * 0x800 at 0x400F0000 / 0x40110000 to 0xBFFFA000, the 0x10000 Mode_Bank at
 * 0x400E0000 / 0x40100000 to 0xBFFEA000, the 0x20000 Bank at 0x400A0000 /
 * 0x400C0000 to 0xBFFCA000. */
static const uint32_t handoff_mk1[][2] = {
	{ 0x00, 0x800 }, { 0x04, 0xBFFFA000 }, { 0x08, 0x400F0000 },
	{ 0x1C, 0x800 }, { 0x20, 0xBFFFA000 }, { 0x24, 0x40110000 },
	{ 0x10, 0x10000 }, { 0x14, 0xBFFEA000 }, { 0x18, 0x400E0000 },
	{ 0x2C, 0x10000 }, { 0x30, 0xBFFEA000 }, { 0x34, 0x40100000 },
	{ 0x38, 0x20000 }, { 0x3C, 0xBFFCA000 }, { 0x40, 0x400A0000 },
	{ 0x54, 0x20000 }, { 0x58, 0xBFFCA000 }, { 0x5C, 0x400C0000 },
};

static const struct fwinput inputs_mk1[] = {
	{ 0x9D, 0, "Alex sub-CPU ready, driven by alex_request() in sio.c" },
	{ 0x70, 0, "HDMI hot-plug detect: 1 makes the camera-on check (0x7D9B0F2F) refuse" },
	{ 0x13, 1, "AV-out cable detect, active low (camera-on check 0x7DA85788, \"ErrLeVideo\")" },
	/* the keys of scan group 1 (pins 0x7DBC13AC, key codes 0x7DBC1360),
	 * active low with pull-ups, all high on the camera at rest */
	{ 0x3D, 1, "shutter button, second stage (key 0x101, TRIG2)" },
	{ 0x0E, 1, "key 0x1215" }, { 0x17, 1, "key 0x120A" },
	{ 0x14, 0, "key 0x121C, the lens mount switch: 1 is a lens on the mount, set by EMU_LENS (lens.c)" },
	{ 0x18, 1, "key 0x1209" }, { 0x19, 1, "key 0x0B" }, { 0x1A, 1, "key 0x87, playback" },
	{ 0x1D, 1, "key 0x2302" },
};

/* scan group 1: pins 0x601A8E00, key codes 0x601A8DB4 */
static const struct fwinput inputs_mk2[] = {
	{ 0x53, 0, "sub-CPU ready" },
	{ 0x70, 0, "HDMI hot-plug detect (camera-on check 0x60041973)" },
	{ 0x1C, 1, "key 0x500, AV-out cable detect (0x6018B3C5)" },
	{ 0x52, 1, "key 0x101, the shutter button's second stage" },
	{ 0x85, 1, "key 0x0B" }, { 0x0E, 1, "key 0x1209" }, { 0x1D, 1, "key 0x1224" },
	{ 0x17, 1, "key 0x120A" }, { 0x10, 1, "key 0x04, OK" }, { 0x0F, 1, "key 0x2302" },
	{ 0xA3, 1, "key 0x1215" },
};

static const struct fwmodel models[] = { {
	.sig = 0x1130, .name = "E-M10",
	.code = 0x7D991020, .code_end = 0x7EB91000, .loaded_to = 0x7D9A0000,
	.vbase = { 0x7D9A0000, 0x7D9C0000, 0x7DA70000 },
	.handoff = handoff_mk1, .nhandoff = N(handoff_mk1), .verbose = 0x60000072,
	.read = 0x7D992410, .read_ret = 0x7D9925A6, .erase = 0x7D9922AC, .write = 0x7D9CBA1C,
	.irq_register = 0x7D9C5AB8, .ipjob_end = 0x7DDE0D09,
	.fopen = 0x7DE9E753, .fopen_ret = 0x7DE9E77D, .fread = 0x7DE9DA47, .fread_ret = 0x7DE9DAD0,
	.fwrite = 0x7DE9D941, .fwrite_ret = 0x7DE9D9CA, .fclose = 0x7DE9D8C7, .fclose_ret = 0x7DE9D93E,
	.findfirst = 0x7DE9E823, .findfirst_ret = 0x7DE9E8BB, .findnext = 0x7DE9E8BE, .findnext_ret = 0x7DE9E91E,
	.findclose = 0x7DE9E921, .findclose_ret = 0x7DE9E97C,
	.key_post = 0x7D9B12A2, .first_display = 0x7DA858F7, .outline_ev = 0x7E221E56,
	.lens_trouble = { 0x7E104AB7, 0x7E104B3D, 0x7E104BC1, 0x7DB32BDF }, .bootstage = 1,
	.pin_table = 0x7D998364, .pin_slots = 0x7DA62FA0,
	.inputs = inputs_mk1, .ninputs = N(inputs_mk1), .lens_pin = 0x14, .adc_battery = 0,
	.dial = { 0, 1, 2, 3, 4, 5, 6, 7, 8 }, .dial_top = 0x282,
	.dev_gain = 0x3D0, .dev_matrix = 0x3E0,
	.alex_req = 0xB6, .alex_rdy = 0x9D, .bc_rq = 0xA3, .bc_rxlen = 0x606C6114,
	.top_state = 0x606C9A72, .layer_pal = 0x7E76515C,
}, {
	.sig = 0x1200, .name = "E-M10 Mark II",
	.code = 0x60021020, .code_end = 0x61480FE0, .loaded_to = 0x60030000,
	.vbase = { 0x60030000, 0x60068000, 0x60128000 }, .onchip_percore = 1,
	.read = 0x600224FB, .read_ret = 0x600226F4, .erase = 0x6002243B, .write = 0x600737E9,
	.irq_register = 0x6006D72F, .ipjob_end = 0x604744A6,
	.fopen = 0x6056570C, .fopen_ret = 0x60565736, .fread = 0x605649BB, .fread_ret = 0x60564A47,
	.fwrite = 0x605648AF, .fwrite_ret = 0x6056493B, .fclose = 0x60564832, .fclose_ret = 0x605648AC,
	.findfirst = 0x605658B2, .findfirst_ret = 0x6056594E, .findnext = 0x60565951, .findnext_ret = 0x605659B4,
	.findclose = 0x605659B7, .findclose_ret = 0x60565A15,
	.key_post = 0x6004241B, .first_display = 0x6018B868,
	.lens_trouble = { 0x607E8DDA, 0x607E8E6F, 0x607E8EFC, 0x6018582D },
	.pin_table = 0x60025C8C, .pin_slots = 0x60115300,
	.inputs = inputs_mk2, .ninputs = N(inputs_mk2), .lens_pin = -1, .adc_battery = 7,
	.dial = { 0, 8, 7, 6, 5, 4, 3, 2, 1 }, .dial_top = 0x1B6,       /* 0x601A8FD8: the ladder runs the other way round */
	.dev_gain = 0x3DC, .dev_matrix = 0x3FC,   /* four sets of gains; its black level is taken to be 0x10 before, as on the E-M10, and reads 0 */
	.alex_req = 0x46, .alex_rdy = 0x53, .bc_rq = 0x40, .bc_rxlen = 0x6182F744,
	.top_state = 0x6184835A, .layer_pal = 0x60F2F95C,
} };

const struct fwmodel *fw = &models[0];

/* the model word is big-endian at +2 of the BIN's first header */
void model_select(const char *bin)
{
	unsigned char h[4];
	FILE *f = fopen(bin, "rb");
	if (!f) { perror(bin); exit(1); }
	if (fread(h, 1, 4, f) != 4) { fprintf(stderr, "%s: short\n", bin); exit(1); }
	fclose(f);
	uint16_t sig = h[2] << 8 | h[3];
	for (int i = 0; i < N(models); i++)
		if (models[i].sig == sig) { fw = &models[i]; return; }
	fprintf(stderr, "%s: model %04x is not one em10emu knows\n", bin, sig);
	exit(1);
}
