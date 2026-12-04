/* ui_theme.h - TEE Media Player PS3: the design system of player/docs/ARCHITECTURE.md as code. Every screen takes its
   colours, type, spacing, radii, shadows, focus style and motion from here and from nowhere else, so that one change
   here changes the whole app.

   Units are the canvas's (1920 x 1080, mp_render.h); every position and size sits on the 8-unit grid unless a font's
   metrics place it (baselines). Colours 0xRRGGBBAA, not premultiplied. Times in microseconds. */
#ifndef MP_UI_THEME_H
#define MP_UI_THEME_H
#include <stdint.h>

/* ---- the canvas -------------------------------------------------------------------------------------------------- */
#define UI_W          1920.0f
#define UI_H          1080.0f
#define UI_SAFE_X     96.0f               /* safe area: left / right */
#define UI_SAFE_Y     64.0f               /* top / bottom */
#define UI_SAFE_R     (UI_W - UI_SAFE_X)  /* 1824 */
#define UI_SAFE_B     (UI_H - UI_SAFE_Y)  /* 1016 */
#define UI_GRID       8.0f

/* ---- colours ----------------------------------------------------------------------------------------------------- */
#define UI_BG_TOP        0x070B14FFu      /* the background: a vertical gradient ... */
#define UI_BG_BOTTOM     0x0E1526FFu
#define UI_TEAL          0x2DD4BFFFu      /* ... with two large soft glows (and the accent gradient teal -> violet) */
#define UI_VIOLET        0x7C6CFFFFu
#define UI_GLOW_ALPHA    0.18f
#define UI_GLOW_RADIUS   600.0f
#define UI_GLOW_SOFT     400.0f
#define UI_GLOW_CYCLE_US 30000000         /* their slow drift */
#define UI_SURFACE       0x151E33C7u      /* surfaces: #151E33 at 78 % ... */
#define UI_SURFACE_LINE  0xFFFFFF0Fu      /* ... with a 2-unit inner line of white at 6 % */
#define UI_SURFACE_FOCUS 0x1B2640FFu      /* the focused card's surface (opaque: it carries the accent ring) */
#define UI_SURFACE_HI    0x1A2338F5u      /* raised panels: dialog, toast */
#define UI_TEXT          0xF4F7FBFFu
#define UI_TEXT2         0xA9B4C8FFu      /* secondary */
#define UI_MUTED         0x6B7790FFu
#define UI_SUCCESS       0x34D399FFu
#define UI_WARNING       0xFBBF24FFu
#define UI_ERROR         0xF87171FFu
#define UI_SHADOW        0x00000073u      /* black 45 % */
#define UI_CHIP_FILL     0xFFFFFF14u      /* white 8 % */
#define UI_TRACK         0xFFFFFF26u      /* white 15 %: bars, switches off */
#define UI_SCRIM         0x000000B8u      /* behind the player's display: black 72 % */
#define UI_DIM           0x0000008Cu      /* behind a dialog: black 55 % */

/* ---- type (Lato; numbers of the statistics Source Code Pro) ------------------------------------------------------ */
enum {
	UI_TY_DISPLAY = 0,                    /* 72 Light */
	UI_TY_TITLE,                          /* 56 Light */
	UI_TY_HEADING,                        /* 40 Regular */
	UI_TY_BODY,                           /* 32 Regular */
	UI_TY_CAPTION,                        /* 26 Regular */
	UI_TY_BADGE,                          /* 22 Bold, tracking +1.5 */
	UI_TY_MONO,                           /* 24 Source Code Pro */
	UI_TY_MONO_S,                         /* 20 Source Code Pro: the statistics panel */
	UI_TY_COUNT
};
typedef struct {
	int font;                             /* MP_FONT_* */
	float size;                           /* units an em */
	float tracking;                       /* units after every glyph */
} ui_type;
extern const ui_type ui_types[UI_TY_COUNT];

/* ---- shapes ------------------------------------------------------------------------------------------------------ */
#define UI_R_CARD        28.0f            /* cards */
#define UI_R_ROW         20.0f            /* list rows */
#define UI_R_PANEL       24.0f            /* toasts, the statistics panel */
#define UI_SHADOW_SOFT   48.0f            /* the cards' shadow: soft 48, 16 down, black 45 % */
#define UI_SHADOW_DY     16.0f
#define UI_LINE_W        2.0f             /* the surfaces' inner line */

/* ---- focus ------------------------------------------------------------------------------------------------------- */
#define UI_FOCUS_SCALE   1.06f            /* a focused card grows to 106 % ... */
#define UI_FOCUS_RING    4.0f             /* ... with a 4-unit outline in the accent gradient ... */
#define UI_FOCUS_GLOW    24.0f            /* ... and a glow: soft 24, accent at 50 % */
#define UI_FOCUS_GLOW_A  0.5f
#define UI_ROW_TINT_A    0.16f            /* the focused list row: tinted with the accent ... */
#define UI_ACCENT_BAR    6.0f             /* ... and a 6-unit accent bar on the left */

/* ---- lists and cards --------------------------------------------------------------------------------------------- */
#define UI_ROW_H         88.0f
#define UI_ROW_GAP       8.0f
#define UI_ROW_PITCH     (UI_ROW_H + UI_ROW_GAP)
#define UI_ICON_LIST     48.0f            /* icons: 48 in lists, 96 on cards (an icon's art fills units 2 - 22 of 24) */
#define UI_ICON_CARD     96.0f
#define UI_CHIP_H        40.0f
#define UI_PAD           32.0f            /* the inner padding of cards and panels */

/* ---- motion ------------------------------------------------------------------------------------------------------ */
#define UI_T_FOCUS       180000           /* focus: 180 ms ease-out cubic (the scale: a gentle spring) */
#define UI_T_SCREEN      280000           /* screen changes: 280 ms, fade + a slide of 40 units */
#define UI_SLIDE         40.0f
#define UI_T_OSD_IN      200000           /* the player's on-screen display: in 200 ms ... */
#define UI_T_OSD_OUT     300000           /* ... out 300 ms after 3 s without input */
#define UI_T_OSD_HOLD    3000000
#define UI_T_TOAST       4000000          /* a toast stays 4 s */
#define UI_T_START       1600000          /* the start screen */
#define UI_SPRING_OMEGA  21.0f            /* the focus spring: settles in about 180 ms, 1.5 % overshoot */
#define UI_SPRING_ZETA   0.8f

#endif
