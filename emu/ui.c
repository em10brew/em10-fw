/* -w: a window on the camera's rear monitor, paced to real time.
 *
 * It shows what the display controller (dcon.c) is set to scan out: its three
 * 8-bit OSD layers at +0x044 / +0x048 / +0x04C, 800x600 canvases with a
 * 896-byte stride of which the monitor shows 720x480, through the OSD
 * driver's palette shadows (0x7E76515C: layer 0, 1, 2; R, G, B, alpha >> 3).
 * The upper layer's shadow has 256 entries but the controller uses only an
 * index's low 7 bits (the firmware's "128Color Layer"): 128-255 show 0-127.
 * Underneath is the live-view picture. The emulator produces no image data
 * (the sensor, its front end and the image processor are modelled only as far
 * as their timing and interrupts), so while the camera driver is in a
 * live-view drive mode (0x606C9A72 >= 3: HS, HSSC, ...) the picture is this
 * computer's webcam (EMU_WEBCAM, default /dev/video0, read through ffmpeg;
 * lavfi:testsrc2 and the like for a test pattern),
 * and black otherwise, as when the camera stops live view for the menu.
 *
 * Keys type the debug shell's `app key` commands: arrows, Return (OK),
 * m (MENU), i (INFO), q (playback), Delete (erase), +/- (zoom), v (movie).
 * Closing the window ends the run; EMU_UI_SHOT=file.ppm keeps the last
 * frame shown. */
#include "emu.h"
#include "models.h"

int ui_on;

#ifdef EMU_UI
#include <SDL.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>

#define W 720
#define H 480
#define FRAME_NS 33333333ull
#define TOP_STATE (fw->top_state)
#define LAYER_PAL (fw->layer_pal)

static SDL_Window *win;
static SDL_Renderer *ren;
static SDL_Texture *tex;
static uint32_t pix[W * H];
static uint64_t next_frame, wall0, shell_at;
static int shell_sent;

static uint8_t cam[W * H * 3];
static int cam_ok;
static pthread_mutex_t cam_lock = PTHREAD_MUTEX_INITIALIZER;

static uint64_t wall_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec;
}

static void *cam_thread(void *arg)
{
	(void)arg;
	const char *dev = getenv("EMU_WEBCAM") ? getenv("EMU_WEBCAM") : "/dev/video0";
	char cmd[512], in[256];
	if (!strncmp(dev, "lavfi:", 6))	/* a test source instead, e.g. lavfi:testsrc2 */
		snprintf(in, sizeof in, "-re -f lavfi -i %s=size=1280x720:rate=30", dev + 6);
	else
		snprintf(in, sizeof in, "-f v4l2 -input_format mjpeg -video_size 1280x720 -i %s", dev);
	snprintf(cmd, sizeof cmd, "ffmpeg -loglevel error %s -vf scale=%d:%d:force_original_aspect_ratio=increase,"
		 "crop=%d:%d -pix_fmt rgb24 -f rawvideo - 2>/dev/null", in, W, H, W, H);
	FILE *f = popen(cmd, "r");
	if (!f) return NULL;
	static uint8_t buf[W * H * 3];
	while (fread(buf, sizeof buf, 1, f) == 1) {
		pthread_mutex_lock(&cam_lock);
		memcpy(cam, buf, sizeof cam);
		cam_ok = 1;
		pthread_mutex_unlock(&cam_lock);
	}
	pclose(f);
	return NULL;
}

static void palette(int layer, int n, uint32_t *pal)
{
	uint32_t p = mem_rd(LAYER_PAL + 4 * layer, 4);
	for (int i = 0; i < 256; i++) {
		pal[i] = 0;
		if (i >= n || !p) continue;
		uint32_t v = mem_rd(p + 4 * (i & 0x7f), 4);	/* bytes R, G, B, alpha >> 3 */
		uint32_t a = ((v >> 24) & 0x1f) * 255 / 31;
		pal[i] = a << 24 | (v & 0xff) << 16 | (v & 0xff00) | ((v >> 16) & 0xff);
	}
}

static void blend(uint32_t *d, uint32_t s)
{
	uint32_t a = s >> 24;
	if (!a) return;
	uint32_t r = ((s >> 16 & 255) * a + (*d >> 16 & 255) * (255 - a)) / 255;
	uint32_t g = ((s >> 8 & 255) * a + (*d >> 8 & 255) * (255 - a)) / 255;
	uint32_t b = ((s & 255) * a + (*d & 255) * (255 - a)) / 255;
	*d = 0xff000000u | r << 16 | g << 8 | b;
}

/* The picture plane under the OSD: Y0 Cb Y1 Cr at the display controller's
 * +0x038 while +0x030 bit 5 is set (playback) or +0x03C with bit 4 (the
 * menus' and mode screens' backgrounds), +0x0A4 low 12 bits wide and +0x0AC
 * high (720x480 on the rear monitor), 1600 bytes to a row, stretched over
 * the window as the panel stretches it. A plane nothing has written (all
 * zero) stays black. */
static void plane(void)
{
	uint32_t on = dcon_reg(0x030), a = on & 0x20 ? dcon_reg(0x038) : on & 0x10 ? dcon_reg(0x03c) : 0;
	uint32_t pw = dcon_reg(0x0a4) & 0xfff, ph = dcon_reg(0x0ac) & 0xfff;
	if (!a || !pw || !ph || pw > 800) return;
	a = 0xA0000000u | (a & 0x1fffffff);
	static uint8_t row[1600];
	for (int y = 0; y < H; y++) {
		mem_read_block(a + (uint32_t)(y * (int)ph / H) * 1600, row, 1600);
		for (int x = 0; x < W; x++) {
			int sx = x * (int)pw / W;
			const uint8_t *q = row + 4 * (sx / 2);
			int Y = q[sx & 1 ? 2 : 0], cb = q[1] - 128, cr = q[3] - 128;
			if (!Y && !q[1] && !q[3]) continue;
			int r = Y + 1402 * cr / 1000, g = Y - (344 * cb + 714 * cr) / 1000, b = Y + 1772 * cb / 1000;
			r = r < 0 ? 0 : r > 255 ? 255 : r;
			g = g < 0 ? 0 : g > 255 ? 255 : g;
			b = b < 0 ? 0 : b > 255 ? 255 : b;
			pix[y * W + x] = 0xff000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
		}
	}
}

static void compose(void)
{
	int live = mem_rd(TOP_STATE, 2) >= 3 && (int16_t)mem_rd(TOP_STATE, 2) < 0x20;
	pthread_mutex_lock(&cam_lock);
	for (int i = 0; i < W * H; i++)
		pix[i] = live && cam_ok ? 0xff000000u | cam[3 * i] << 16 | cam[3 * i + 1] << 8 | cam[3 * i + 2] : 0xff000000u;
	pthread_mutex_unlock(&cam_lock);
	if (!live) plane();
	static const struct { uint32_t reg; int layer, n; } layers[] = {
		{ 0x044, 0, 32 }, { 0x048, 1, 32 }, { 0x04c, 2, 256 },
	};
	uint32_t enabled = dcon_reg(0x030);
	static uint8_t row[W];
	uint32_t pal[256];
	for (int l = 0; l < 3; l++) {
		uint32_t base = dcon_reg(layers[l].reg);
		if (!(enabled >> l & 1) || !base) continue;
		palette(layers[l].layer, layers[l].n, pal);
		uint32_t a = 0xA0000000u | (base & 0x1fffffff);
		for (int y = 0; y < H; y++) {
			mem_read_block(a + y * 896, row, W);
			for (int x = 0; x < W; x++) blend(&pix[y * W + x], pal[row[x]]);
		}
	}
}

static void key(SDL_Keycode k)
{
	const char *c = NULL;
	switch (k) {
	case SDLK_UP: c = "u"; break;
	case SDLK_DOWN: c = "d"; break;
	case SDLK_LEFT: c = "l"; break;
	case SDLK_RIGHT: c = "r"; break;
	case SDLK_RETURN: case SDLK_KP_ENTER: c = "o"; break;
	case SDLK_m: c = "m"; break;
	case SDLK_i: c = "i"; break;
	case SDLK_q: c = "q"; break;
	case SDLK_DELETE: case SDLK_BACKSPACE: c = "e"; break;
	case SDLK_PLUS: case SDLK_EQUALS: case SDLK_KP_PLUS: c = "zu"; break;
	case SDLK_MINUS: case SDLK_KP_MINUS: c = "zd"; break;
	case SDLK_v: c = "mv"; break;
	}
	if (!c) return;
	char line[32];
	snprintf(line, sizeof line, "app key %s", c);
	sio_type(line);
}

void ui_init(void)
{
	if (SDL_Init(SDL_INIT_VIDEO)) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); exit(1); }
	win = SDL_CreateWindow("E-M10 (em10emu)", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
			       W * 3 / 2, H * 3 / 2, SDL_WINDOW_RESIZABLE);
	ren = SDL_CreateRenderer(win, -1, 0);
	SDL_RenderSetLogicalSize(ren, W, H);
	tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, W, H);
	pthread_t t;
	if (!getenv("EMU_NOWEBCAM")) pthread_create(&t, NULL, cam_thread, NULL);
	wall0 = wall_ns();
	next_frame = FRAME_NS;
	shell_at = 3000000000ull;	/* the debug shell takes ':' once it is up */
}

void ui_tick(void)
{
	if (!shell_sent && emu_ns >= shell_at) { sio_type(":"); shell_sent = 1; }
	if (emu_ns < next_frame) return;
	next_frame = emu_ns + FRAME_NS;
	uint64_t t0 = wall_ns();
	SDL_Event e;
	while (SDL_PollEvent(&e)) {
		if (e.type == SDL_QUIT) emu_stop = 1;
		if (e.type == SDL_KEYDOWN && !e.key.repeat && shell_sent) key(e.key.keysym.sym);
	}
	compose();
	if (getenv("EMU_UI_SHOT")) {	/* the last frame shown, as PPM */
		FILE *f = fopen(getenv("EMU_UI_SHOT"), "wb");
		if (f) {
			fprintf(f, "P6\n%d %d\n255\n", W, H);
			for (int i = 0; i < W * H; i++) { uint8_t c[3] = { pix[i] >> 16, pix[i] >> 8, pix[i] }; fwrite(c, 3, 1, f); }
			fclose(f);
		}
	}
	SDL_UpdateTexture(tex, NULL, pix, W * 4);
	SDL_RenderClear(ren);
	SDL_RenderCopy(ren, tex, NULL, NULL);
	SDL_RenderPresent(ren);
	static uint64_t spent, frames;
	spent += wall_ns() - t0; frames++;
	if (getenv("EMU_UI_STATS") && frames % 150 == 0)
		logmsg("ui: %.1f ms per frame drawn, virtual %.1f s, wall %.1f s\n", spent / 1e6 / frames, emu_ns / 1e9, (wall_ns() - wall0) / 1e9);
	uint64_t now = wall_ns() - wall0;	/* never run ahead of real time */
	if (emu_ns > now) usleep((emu_ns - now) / 1000);
}

uint64_t ui_next_event(void)
{
	return next_frame;
}

#else
void ui_init(void) { fprintf(stderr, "em10emu was built without SDL2: no -w\n"); exit(1); }
void ui_tick(void) {}
uint64_t ui_next_event(void) { return UINT64_MAX; }
#endif
