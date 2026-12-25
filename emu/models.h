/* What em10emu knows about a firmware by address. The model word of the
 * BIN's first header picks the entry; everything about the hardware itself
 * stays in the device files. The Mark II's addresses: notes/em10mk2.md. */
#ifndef MODELS_H
#define MODELS_H
#include <stdint.h>

struct fwinput { int pin, level; const char *what; };

struct fwmodel {
	uint16_t sig;
	const char *name;
	uint32_t code, code_end;       /* block 00's run address and end */
	uint32_t loaded_to;            /* the boot loader fills RAM up to here */
	uint32_t vbase[3];             /* each core's vector page */
	int onchip_percore;            /* separate 0x47000000 RAM per core (soc.c) */
	const uint32_t (*handoff)[2];                   /* at 0x60000000 */
	int nhandoff;
	uint32_t verbose;              /* u8: the firmware's debug print level */

	/* hle.c: entry, and the routine's own ret where the hook replaces it */
	uint32_t read, read_ret, erase, write, irq_register, ipjob_end;
	uint32_t fopen, fopen_ret, fread, fread_ret, fwrite, fwrite_ret, fclose, fclose_ret;
	uint32_t findfirst, findfirst_ret, findnext, findnext_ret, findclose, findclose_ret;
	uint32_t key_post, first_display, outline_ev, lens_trouble[4];
	int bootstage;                 /* the boot loader's hooks are known (EMU_BOOT) */

	/* gpio.c, adc.c, sio.c */
	uint32_t pin_table, pin_slots;
	const struct fwinput *inputs;
	int ninputs;
	int lens_pin;                  /* the mount switch, -1 where it is a power input */
	int adc_battery;               /* the scan unit's bit for the battery (driver channel 0x04) */
	uint8_t dial[9];               /* dial position of each EMU_DIAL number */
	uint16_t dev_gain, dev_matrix;  /* white balance gains and colour matrix in a develop job's parameters (img.c) */
	uint16_t dial_top;             /* and where the last position's band ends */
	int alex_req, alex_rdy, bc_rq; /* sub-CPU request, ready, and its own request */
	uint32_t bc_rxlen;

	/* ui.c */
	uint32_t top_state, layer_pal;
};

extern const struct fwmodel *fw;
void model_select(const char *bin);

#endif
