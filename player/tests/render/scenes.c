/* scenes.c - the renderer tests' scenes (scenes.h). Portable C: the Mac test and the PS3 test program draw them. */
#include <stdlib.h>
#include <string.h>

#ifdef __PPU__
#include <malloc.h>
#endif

#include "scenes.h"

/* ---- textures and pictures ------------------------------------------------------------------------------------ */
static uint8_t tex_rgba[64 * 64 * 4], tex_a8[32 * 32], tex_sdf[64 * 64];
static mp_tex *tex[TX_COUNT];
static uint8_t *pic_block;                    /* 1 MB, 1 MB aligned: pictures 0 .. 3 */
static uint8_t *pic_other;                    /* picture 4: elsewhere, a pitch the RSX cannot take directly */
static mp_video_planes pic[SCENE_PICTURES];

#define PIC_BLOCK (1u << 20)

static void make_textures(void)
{
	int x, y;

	/* RGBA: 8 x 8 blocks in six colours; the right half half-transparent, the bottom right corner a fading ramp */
	static const uint8_t col[6][3] = { { 240, 80, 60 }, { 60, 200, 120 }, { 70, 110, 250 }, { 250, 210, 60 },
	                                   { 230, 230, 230 }, { 40, 40, 50 } };
	for (y = 0; y < 64; y++)
		for (x = 0; x < 64; x++) {
			uint8_t *p = tex_rgba + 4 * (y * 64 + x);
			const uint8_t *c = col[((x / 8) + 2 * (y / 8)) % 6];

			p[0] = c[0];
			p[1] = c[1];
			p[2] = c[2];
			p[3] = x < 32 ? 255 : (y < 48 ? 128 : (uint8_t)(255 - (x - 32) * 8));
		}
	/* A8: a horizontal ramp */
	for (y = 0; y < 32; y++)
		for (x = 0; x < 32; x++)
			tex_a8[y * 32 + x] = (uint8_t)(x * 8 + (x == 31 ? 7 : 0));
	/* SDF8: a disc of radius 20 texels at (32, 32), spread 8 texels (127 steps a spread), exact at texel centres */
	for (y = 0; y < 64; y++)
		for (x = 0; x < 64; x++) {
			const float dx = (float)x + 0.5f - 32.0f, dy = (float)y + 0.5f - 32.0f;
			float d = 20.0f, v;
			/* sqrt without libm: Newton from a good start */
			float s = dx * dx + dy * dy, r = s > 1.0f ? s * 0.5f : 1.0f;
			int i;

			for (i = 0; i < 20; i++)
				r = 0.5f * (r + s / r);
			d -= r;                                   /* > 0 inside */
			v = 128.0f + d * 127.0f / 8.0f;
			v = v < 0.0f ? 0.0f : v > 255.0f ? 255.0f : v;
			tex_sdf[y * 64 + x] = (uint8_t)(v + 0.5f);
		}
}

/* a picture's planes: 2 x 2 colour blocks (Y, U, V each), or a gradient */
static void fill_blocks(uint8_t *y, int sy, uint8_t *u, uint8_t *v, int sc, int w, int h)
{
	static const uint8_t blk[4][3] = { { 81, 90, 240 }, { 145, 54, 34 }, { 41, 240, 110 }, { 180, 160, 100 } };
	const int cw = (w + 1) / 2, ch = (h + 1) / 2;
	int i, j;

	for (j = 0; j < h; j++)
		for (i = 0; i < w; i++)
			y[j * sy + i] = blk[(i >= w / 2) + 2 * (j >= h / 2)][0];
	for (j = 0; j < ch; j++)
		for (i = 0; i < cw; i++) {
			const int b = (i >= cw / 2) + 2 * (j >= ch / 2);

			u[j * sc + i] = blk[b][1];
			v[j * sc + i] = blk[b][2];
		}
}

static void make_pictures(void)
{
	uint8_t *m = pic_block;
	int i, j;

	/* pictures 0 - 2: the same 256 x 144 planes (strides 320 / 192), as BT.709 video, BT.601 video, BT.709 full */
	fill_blocks(m, 320, m + 65536, m + 65536 + 16384, 192, 256, 144);
	for (i = 0; i < 3; i++) {
		pic[i].y = m;
		pic[i].u = m + 65536;
		pic[i].v = m + 65536 + 16384;
		pic[i].stride_y = 320;
		pic[i].stride_c = 192;
		pic[i].width = 256;
		pic[i].height = 144;
	}
	pic[1].bt601 = 1;
	pic[2].full_range = 1;
	/* picture 3: a 64 x 36 gradient (Y along x, V along y), BT.709 video, at 128 KB */
	m = pic_block + 131072;
	for (j = 0; j < 36; j++)
		for (i = 0; i < 64; i++)
			m[j * 64 + i] = (uint8_t)(16 + i * 3);
	for (j = 0; j < 18; j++)
		for (i = 0; i < 32; i++) {
			m[4096 + j * 64 + i] = (uint8_t)(128 - 40 + i * 2);
			m[8192 + j * 64 + i] = (uint8_t)(128 - 50 + j * 6);
		}
	pic[3].y = m;
	pic[3].u = m + 4096;
	pic[3].v = m + 8192;
	pic[3].stride_y = 64;
	pic[3].stride_c = 64;
	pic[3].width = 64;
	pic[3].height = 36;
	/* picture 4: 100 x 60 blocks, strides 100 / 50 (not a multiple of 16: the PS3 backend copies it) */
	m = pic_other;
	fill_blocks(m, 100, m + 6000, m + 6000 + 1500, 50, 100, 60);
	pic[4].y = m;
	pic[4].u = m + 6000;
	pic[4].v = m + 7500;
	pic[4].stride_y = 100;
	pic[4].stride_c = 50;
	pic[4].width = 100;
	pic[4].height = 60;
}

int scene_setup(void)
{
	void *p = NULL;

	make_textures();
#ifdef __PPU__
	p = memalign(PIC_BLOCK, PIC_BLOCK);
#else
	if (posix_memalign(&p, PIC_BLOCK, PIC_BLOCK) != 0)
		p = NULL;
#endif
	pic_block = p;
	pic_other = malloc(16384);
	if (!pic_block || !pic_other)
		return -1;
	memset(pic_block, 0, PIC_BLOCK);
	memset(pic_other, 0, 16384);
	make_pictures();
	tex[TX_RGBA] = mp_tex_create(64, 64, MP_TEX_RGBA8, tex_rgba);
	tex[TX_A8] = mp_tex_create(32, 32, MP_TEX_A8, tex_a8);
	tex[TX_SDF] = mp_tex_create(64, 64, MP_TEX_SDF8, tex_sdf);
	return tex[TX_RGBA] && tex[TX_A8] && tex[TX_SDF] ? 0 : -1;
}

void scene_teardown(void)
{
	int i;

	for (i = 0; i < TX_COUNT; i++) {
		mp_tex_free(tex[i]);
		tex[i] = NULL;
	}
	free(pic_block);
	free(pic_other);
	pic_block = pic_other = NULL;
}

void scene_texture(int k, int *w, int *h, int *format, const uint8_t **pixels)
{
	switch (k) {
	case TX_RGBA: *w = 64; *h = 64; *format = MP_TEX_RGBA8; *pixels = tex_rgba; break;
	case TX_A8: *w = 32; *h = 32; *format = MP_TEX_A8; *pixels = tex_a8; break;
	default: *w = 64; *h = 64; *format = MP_TEX_SDF8; *pixels = tex_sdf; break;
	}
}

const mp_video_planes *scene_picture(int k)
{
	return k >= 0 && k < SCENE_PICTURES ? &pic[k] : NULL;
}

void scene_picture_memory(void **base, uint32_t *size)
{
	*base = pic_block;
	*size = PIC_BLOCK;
}

/* ---- the operations ---------------------------------------------------------------------------------------------- */
#define RECT(X, Y, W, H, RAD, TOP, BOT) { .op = OP_RECT, .r = { X, Y, W, H }, .a = RAD, .c0 = TOP, .c1 = BOT }
#define SOFT(X, Y, W, H, RAD, S, C) { .op = OP_SOFT, .r = { X, Y, W, H }, .a = RAD, .b = S, .c0 = C }
#define STROKE(X, Y, W, H, RAD, S, C) { .op = OP_STROKE, .r = { X, Y, W, H }, .a = RAD, .b = S, .c0 = C }
#define CIRCLE(X, Y, RAD, S, C) { .op = OP_CIRCLE, .x = { X }, .y = { Y }, .a = RAD, .b = S, .c0 = C }
#define TRI(X0, Y0, X1, Y1, X2, Y2, C) { .op = OP_TRI, .x = { X0, X1, X2 }, .y = { Y0, Y1, Y2 }, .c0 = C }
#define IMAGE(X, Y, W, H, T, U0, V0, U1, V1, C) \
	{ .op = OP_IMAGE, .r = { X, Y, W, H }, .tex = T, .u0 = U0, .v0 = V0, .u1 = U1, .v1 = V1, .c0 = C }
#define SDF(X, Y, W, H, C, PPU, WT) \
	{ .op = OP_SDF, .r = { X, Y, W, H }, .tex = TX_SDF, .u0 = 0, .v0 = 0, .u1 = 1, .v1 = 1, .c0 = C, .ppu = PPU, .weight = WT }
#define VIDEO(X, Y, W, H, P) { .op = OP_VIDEO, .r = { X, Y, W, H }, .video = P }
#define CLIP(X, Y, W, H) { .op = OP_PUSH_CLIP, .r = { X, Y, W, H } }
#define UNCLIP { .op = OP_POP_CLIP }
#define OPACITY(A) { .op = OP_PUSH_OPACITY, .a = A }
#define UNOPACITY { .op = OP_POP_OPACITY }
#define TEXT(F, S, X, Y, C, T) { .op = OP_TEXT, .font = F, .size = S, .x = { X }, .y = { Y }, .c0 = C, .text = T }
#define TEXT_IN(F, S, X, Y, W, H, A, C, T) \
	{ .op = OP_TEXT_IN, .font = F, .size = S, .r = { X, Y, W, H }, .align = A, .c0 = C, .text = T }
#define TRACKED(F, S, TR, X, Y, C, T) \
	{ .op = OP_TEXT_TRACKED, .font = F, .size = S, .b = TR, .x = { X }, .y = { Y }, .c0 = C, .text = T }

/* every primitive: crisp and half-covered edges, gradients, radii, strokes, soft edges, circles, triangles, a large
   panel (split into FILL and SHAPE) and a large glow running off the screen */
static const sop shapes[] = {
	RECT(-200, 860, 2300, 400, 0, 0x101828FFu, 0x1E2A44FFu),          /* a gradient across the bottom, off screen */
	RECT(100, 100, 200, 100, 0, 0xF87171FFu, 0xF87171FFu),           /* crisp */
	RECT(330.5f, 100, 99, 100.5f, 0, 0xF87171FFu, 0xF87171FFu),      /* edges through pixel centres */
	RECT(460, 100, 200, 300, 0, 0x2DD4BFFFu, 0x7C6CFFFFu),           /* vertical gradient */
	RECT(700, 100, 300, 200, 40, 0xF4F7FBFFu, 0xF4F7FBFFu),          /* rounded */
	RECT(1040, 100, 300, 200, 150, 0xFBBF24FFu, 0x34D399FFu),        /* a pill (radius clamped to 100) */
	STROKE(1380, 100, 300, 200, 28, 3.5f, 0xF4F7FBFFu),              /* outline, inner edge half-covered */
	STROKE(1720, 100, 150, 150, 75, 8, 0x7C6CFFC0u),                 /* a ring */
	SOFT(100, 450, 300, 200, 28, 48, 0x000000AAu),                   /* a shadow */
	RECT(100, 430, 300, 200, 28, 0x151E33FFu, 0x151E33FFu),
	CIRCLE(600, 550, 80, 0, 0x34D399FFu),                            /* crisp circle */
	CIRCLE(850, 550, 100, 120, 0x7C6CFF80u),                         /* soft circle */
	CIRCLE(1060.25f, 550.75f, 3, 0, 0xF4F7FBFFu),                    /* a small dot */
	TRI(1150, 450, 1350, 550, 1150, 650, 0xF4F7FBFFu),               /* play symbol */
	TRI(1400, 650, 1500, 450.5f, 1600, 650, 0xFBBF24FFu),
	TRI(1630, 480, 1710, 520, 1660, 640, 0x2DD4BFFFu),            /* (its sharpest corner 33 degrees) */
	RECT(80, 720, 1000, 300, 28, 0x182238FFu, 0x0E1526FFu),          /* a large panel: inside drawn by FILL */
	STROKE(80, 720, 1000, 300, 28, 2, 0xFFFFFF18u),                  /* its hairline */
	CIRCLE(1700, 900, 600, 400, 0x2DD4BF2Eu),                        /* a glow beyond the screen's edge */
	RECT(1200, 760, 500, 200, 20, 0xFFFFFF40u, 0xFFFFFF00u),         /* a transparent gradient over the glow */
};

/* clips (nested, fractional, empty) and opacity (nested, clamped), over shapes and an image */
static const sop clip[] = {
	RECT(0, 0, 1920, 1080, 0, 0x0E1526FFu, 0x070B14FFu),
	CLIP(100, 100, 500, 300),
	RECT(50, 50, 700, 500, 24, 0xF87171FFu, 0xF87171FFu),
	CIRCLE(350, 250, 200, 60, 0xFBBF24C0u),
	UNCLIP,
	CLIP(700.3f, 100.7f, 400.4f, 300.2f),
	RECT(650, 50, 600, 500, 0, 0x34D399FFu, 0x2DD4BFFFu),
	CLIP(800, 150, 100, 100),
	RECT(700, 100, 400, 300, 0, 0xF4F7FBFFu, 0xF4F7FBFFu),
	UNCLIP,
	UNCLIP,
	OPACITY(0.5f),
	RECT(100, 500, 300, 200, 16, 0xF4F7FBFFu, 0xF4F7FBFFu),
	OPACITY(0.5f),
	RECT(450, 500, 300, 200, 16, 0xF4F7FBFFu, 0xF4F7FBFFu),
	OPACITY(2.0f),
	RECT(800, 500, 300, 200, 16, 0xF4F7FBFFu, 0xF4F7FBFFu),
	UNOPACITY,
	UNOPACITY,
	UNOPACITY,
	CLIP(1200, 500, 300, 300),
	OPACITY(0.7f),
	IMAGE(1100, 450, 512, 512, TX_RGBA, 0, 0, 1, 1, 0xFFFFFFFFu),
	UNOPACITY,
	UNCLIP,
	CLIP(1300, 100, 0, 200),                                         /* empty: nothing drawn */
	RECT(1250, 50, 400, 400, 0, 0xFF0000FFu, 0xFF0000FFu),
	UNCLIP,
	UNCLIP,                                                          /* one pop too many: harmless */
	RECT(1700, 100, 120, 120, 12, 0x7C6CFFFFu, 0x7C6CFFFFu),
	OPACITY(0.0f),
	RECT(1700, 300, 120, 120, 12, 0xFF0000FFu, 0xFF0000FFu),        /* invisible */
	UNOPACITY,
};

/* textures: RGBA scaled and 1:1, a part of it tinted, A8, the SDF disc crisp / large / thickened / soft */
static const sop images[] = {
	RECT(60, 60, 1800, 960, 32, 0x2A3550FFu, 0x0E1526FFu),
	IMAGE(100, 100, 256, 256, TX_RGBA, 0, 0, 1, 1, 0xFFFFFFFFu),
	IMAGE(400, 100, 64, 64, TX_RGBA, 0, 0, 1, 1, 0xFFFFFFFFu),
	IMAGE(500, 100, 256, 128, TX_RGBA, 0, 0, 0.5f, 0.25f, 0xFF8080FFu),
	IMAGE(800, 100, 256, 256, TX_A8, 0, 0, 1, 1, 0x2DD4BFFFu),
	IMAGE(1100, 100, 128, 128, TX_A8, 0, 0, 1, 1, 0xF4F7FB80u),
	SDF(100, 450, 64, 64, 0xF4F7FBFFu, 8.0f / 127.0f, 0),
	SDF(250, 450, 256, 256, 0xF4F7FBFFu, 4 * 8.0f / 127.0f, 0),
	SDF(550, 450, 256, 256, 0xFBBF24FFu, 4 * 8.0f / 127.0f, 24),
	SDF(850, 450, 256, 256, 0x7C6CFFFFu, 8.0f / 127.0f, 0),          /* an edge 4 pixels soft */
	SDF(1150, 450, 512, 512, 0x34D399FFu, 8 * 8.0f / 127.0f, -16),
	OPACITY(0.5f),
	IMAGE(1300, 100, 256, 256, TX_RGBA, 0.25f, 0.25f, 0.75f, 0.75f, 0xFFFFFFFFu),
	UNOPACITY,
};

/* pictures: BT.709 video / BT.601 video / BT.709 full range, a gradient scaled up, a copied picture with opacity */
static const sop video[] = {
	VIDEO(60, 60, 880, 495, 0),
	VIDEO(980, 60, 880, 495, 1),
	VIDEO(60, 570, 880, 495, 2),
	VIDEO(980, 570, 420, 236.25f, 3),
	OPACITY(0.6f),
	VIDEO(1440, 570, 400, 240, 4),
	UNOPACITY,
};

#define U_AE "\xC3\x84"
#define U_OE "\xC3\x96"
#define U_UE "\xC3\x9C"
#define U_ae "\xC3\xA4"
#define U_oe "\xC3\xB6"
#define U_ue "\xC3\xBC"
#define U_ss "\xC3\x9F"
#define U_EUR "\xE2\x82\xAC"
#define U_DASH "\xE2\x80\x93"

/* text: sizes 16 - 120 on black (the Mac test compares them with FreeType), boxes with alignment and the ellipsis,
   tracking, the fallback box, the mono face */
static const sop text[] = {
	TEXT(MP_FONT_REGULAR, 16, 80.3f, 60, 0xFFFFFFFFu, "Hamburg " U_AE "pfel " U_OE "l " U_UE "ber Stra" U_ss "e 0123456789 " U_EUR),
	TEXT(MP_FONT_REGULAR, 24, 80.3f, 110, 0xFFFFFFFFu, "Hamburg " U_AE "pfel " U_OE "l " U_UE "ber Stra" U_ss "e 0123456789"),
	TEXT(MP_FONT_REGULAR, 32, 80.6f, 170, 0xFFFFFFFFu, "AVATAR Wolke Typography " U_ae U_oe U_ue),
	TEXT(MP_FONT_REGULAR, 48, 80, 250, 0xFFFFFFFFu, "TEE Media Player " U_DASH " Bibliothek"),
	TEXT(MP_FONT_REGULAR, 72, 80, 360, 0xFFFFFFFFu, "Einstellungen"),
	TEXT(MP_FONT_REGULAR, 120, 80, 520, 0xFFFFFFFFu, "Hag 4K"),
	TEXT(MP_FONT_MONO, 24, 80, 600, 0xA9B4C8FFu, "58.2 fps | Puffer 4/12 | A/V +12 ms"),
	TEXT(MP_FONT_REGULAR, 32, 80, 680, 0xFFFFFFFFu, "Box: \xE4\xB8\xAD | bad: \x80\xC3 | ctl:\x01\x02|"),
	TRACKED(MP_FONT_BOLD, 22, 1.5f, 80, 740, 0x2DD4BFFFu, "BADGE TRACKED"),
	STROKE(1100, 40, 700, 70, 0, 1, 0x6B7790FFu),
	TEXT_IN(MP_FONT_REGULAR, 32, 1100, 40, 700, 70, MP_ALIGN_LEFT, 0xF4F7FBFFu, "Links ausgerichtet"),
	STROKE(1100, 130, 700, 70, 0, 1, 0x6B7790FFu),
	TEXT_IN(MP_FONT_REGULAR, 32, 1100, 130, 700, 70, MP_ALIGN_CENTER, 0xF4F7FBFFu, "Zentriert"),
	STROKE(1100, 220, 700, 70, 0, 1, 0x6B7790FFu),
	TEXT_IN(MP_FONT_REGULAR, 32, 1100, 220, 700, 70, MP_ALIGN_RIGHT, 0xF4F7FBFFu, "Rechts"),
	STROKE(1100, 310, 400, 70, 0, 1, 0x6B7790FFu),
	TEXT_IN(MP_FONT_REGULAR, 32, 1100, 310, 400, 70, MP_ALIGN_LEFT, 0xF4F7FBFFu,
	        "Ein sehr langer Dateiname der nicht passt.webm"),
	STROKE(1100, 400, 400, 70, 0, 1, 0x6B7790FFu),
	TEXT_IN(MP_FONT_REGULAR, 32, 1100, 400, 400, 70, MP_ALIGN_RIGHT, 0xF4F7FBFFu, "Noch ein langer Name, rechts"),
	TEXT(MP_FONT_REGULAR, 26, 1100, 540, 0xA9B4C8FFu, "Kerning: AV To Ta Yo LT P. W."),
	TEXT(MP_FONT_REGULAR, 22, 1100, 600, 0x6B7790FFu, "\xE2\x80\x9C" "Zitat" "\xE2\x80\x9D" " \xE2\x80\xA2 \xE2\x86\x90 \xE2\x86\x92 \xE2\x96\xB6"),
};

/* the design system: background, glows, cards with shadows and focus, a list, text */
static const sop ui[] = {
	RECT(0, 0, 1920, 1080, 0, 0x070B14FFu, 0x0E1526FFu),
	CIRCLE(420, 260, 600, 400, 0x2DD4BF2Eu),
	CIRCLE(1500, 820, 600, 400, 0x7C6CFF2Eu),
	TEXT(MP_FONT_LIGHT, 56, 96, 130, 0xF4F7FBFFu, "TEE Media Player"),
	TEXT(MP_FONT_REGULAR, 26, 1600, 120, 0xA9B4C8FFu, "21:47"),
	SOFT(96, 256, 340, 360, 28, 48, 0x00000073u),
	RECT(96, 240, 340, 360, 28, 0x151E33C7u, 0x151E33C7u),
	STROKE(96, 240, 340, 360, 28, 2, 0xFFFFFF0Fu),
	TEXT_IN(MP_FONT_REGULAR, 32, 96, 500, 340, 60, MP_ALIGN_CENTER, 0xA9B4C8FFu, "USB 1"),
	SOFT(476, 246, 361, 382, 30, 24, 0x2DD4BF80u),
	SOFT(476, 256, 361, 382, 30, 48, 0x00000073u),
	RECT(486, 229, 341, 382, 30, 0x1B2540F0u, 0x151E33F0u),
	STROKE(482, 225, 349, 390, 32, 4, 0x2DD4BFFFu),
	TEXT_IN(MP_FONT_REGULAR, 32, 486, 500, 341, 60, MP_ALIGN_CENTER, 0xF4F7FBFFu, "Interne Festplatte"),
	SOFT(876, 256, 340, 360, 28, 48, 0x00000073u),
	RECT(876, 240, 340, 360, 28, 0x151E33C7u, 0x151E33C7u),
	TEXT_IN(MP_FONT_REGULAR, 32, 876, 500, 340, 60, MP_ALIGN_CENTER, 0xA9B4C8FFu, "Einstellungen"),
	RECT(96, 700, 900, 88, 20, 0x2DD4BF30u, 0x7C6CFF30u),
	RECT(96, 700, 6, 88, 3, 0x2DD4BFFFu, 0x7C6CFFFFu),
	TEXT(MP_FONT_REGULAR, 32, 140, 756, 0xF4F7FBFFu, "Elden Ring 1440p60.webm"),
	TEXT(MP_FONT_REGULAR, 32, 140, 844, 0xA9B4C8FFu, "London 4K.webm"),
	TRACKED(MP_FONT_BOLD, 22, 1.5f, 1100, 756, 0x34D399FFu, "VP9 \xC2\xB7 2560 X 1440 \xC2\xB7 60 FPS"),
	TRI(1110, 820, 1110, 880, 1160, 850, 0xF4F7FBFFu),
	RECT(1200, 840, 600, 8, 4, 0xFFFFFF26u, 0xFFFFFF26u),
	RECT(1200, 840, 380, 8, 4, 0x2DD4BFFFu, 0x7C6CFFFFu),
	CIRCLE(1580, 844, 12, 0, 0xF4F7FBFFu),
};

#define N(a) ((int)(sizeof(a) / sizeof((a)[0])))

const sop *scene_ops(int s, int *n)
{
	switch (s) {
	case SC_SHAPES: *n = N(shapes); return shapes;
	case SC_CLIP: *n = N(clip); return clip;
	case SC_IMAGES: *n = N(images); return images;
	case SC_VIDEO: *n = N(video); return video;
	case SC_TEXT: *n = N(text); return text;
	default: *n = N(ui); return ui;
	}
}

const char *scene_name(int s)
{
	static const char *const names[SC_COUNT] = { "shapes", "clip", "images", "video", "text", "ui" };

	return s >= 0 && s < SC_COUNT ? names[s] : "?";
}

uint32_t scene_clear(int s)
{
	return s == SC_TEXT ? 0x000000FFu : 0x0B1020FFu;
}

void scene_draw_ops(const sop *ops, int n)
{
	int i, dw = 1920, dh = 1080;
	float scale;

	mp_render_display_size(&dw, &dh);
	scale = (float)dw / 1920.0f < (float)dh / 1080.0f ? (float)dw / 1920.0f : (float)dh / 1080.0f;
	for (i = 0; i < n; i++) {
		const sop *o = &ops[i];

		switch (o->op) {
		case OP_RECT: mp_r_rect(o->r, o->a, o->c0, o->c1); break;
		case OP_SOFT: mp_r_rect_soft(o->r, o->a, o->b, o->c0); break;
		case OP_STROKE: mp_r_rect_stroke(o->r, o->a, o->b, o->c0); break;
		case OP_CIRCLE: mp_r_circle(o->x[0], o->y[0], o->a, o->b, o->c0); break;
		case OP_TRI: mp_r_triangle(o->x[0], o->y[0], o->x[1], o->y[1], o->x[2], o->y[2], o->c0); break;
		case OP_IMAGE: mp_r_image(o->r, tex[o->tex], o->u0, o->v0, o->u1, o->v1, o->c0); break;
		/* ppu: display pixels a step at 1080p, scaled to the display */
		case OP_SDF: mp_r_sdf(o->r, tex[o->tex], o->u0, o->v0, o->u1, o->v1, o->c0, o->ppu * scale, o->weight); break;
		case OP_VIDEO: mp_r_video(o->r, &pic[o->video]); break;
		case OP_PUSH_CLIP: mp_r_push_clip(o->r); break;
		case OP_POP_CLIP: mp_r_pop_clip(); break;
		case OP_PUSH_OPACITY: mp_r_push_opacity(o->a); break;
		case OP_POP_OPACITY: mp_r_pop_opacity(); break;
		case OP_TEXT: mp_text_draw(o->font, o->size, o->x[0], o->y[0], o->c0, o->text); break;
		case OP_TEXT_IN: mp_text_draw_in(o->font, o->size, o->r, o->align, o->c0, o->text); break;
		case OP_TEXT_TRACKED: mp_text_draw_tracked(o->font, o->size, o->b, o->x[0], o->y[0], o->c0, o->text); break;
		default: break;
		}
	}
}

void scene_draw(int s)
{
	int n;
	const sop *ops = scene_ops(s, &n);

	scene_draw_ops(ops, n);
}
