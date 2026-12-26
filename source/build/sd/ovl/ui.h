/* Morpheus drawing primitives (asm, build_morpheus.py chunk B) and menu state, for C screens.
 * They read the state block through x28 (the menu's frame): everything here is compiled with -ffixed-x28 and only
 * draws when called from the menu (menu_open / menu_probe). Addresses: build_morpheus writes <image>.syms.json. */
#ifndef MORPHEUS_UI_H
#define MORPHEUS_UI_H
#include "../lk.h"

#ifdef MORPHEUS_DEV                     /* the C screens draw through look.c (more letters, themes); asm_* = the asm primitives */
void m_fill(int x, int y, int w, int h, int c) __asm__("g_fill");
int m_text(int x, int y, const char *s, int scale, int c, int spacing) __asm__("g_text");
void asm_fill(int x, int y, int w, int h, int c) __asm__("m_fill");
int asm_text(int x, int y, const char *s, int scale, int c, int spacing) __asm__("m_text");
#define C_READ 16                       /* the blue of reading / checking, not changed by the theme */
#define READ_RGB 0xff1e5affu
#else
void m_fill(int x, int y, int w, int h, int c);
int m_text(int x, int y, const char *s, int scale, int c, int spacing);   /* -> end x */
#endif
void m_box(int x, int y, int w, int h, int c);
void m_header(void);            /* clear screen, title, chips (slot + battery from the menu's info) */
void m_flush(void);
#ifdef MORPHEUS_DEV
const char *tr(const char *s) __attribute__((format_arg(1)));           /* menu language (cfg.c) */
#define m_text(x, y, s, sc, c, sp) m_text(x, y, tr(s), sc, c, sp)
#endif

/* palette indices (morpheus_layout.PAL) */
enum { C_BG, C_TITLE, C_DEPTH, C_FRAME, C_SUB, C_ITEM, C_LABEL, C_BLUE, C_RED, C_SOON, C_OK, C_WARN, C_FAIL, C_INFO,
       C_WHITE, C_BATT };
#ifndef SCR_W                   /* device file SCREEN_W, SCREEN_H */
#define SCR_W 1080
#define SCR_H 2460
#endif
#ifndef FOOT_Y                  /* footer text / rule y (device file FOOT_Y, FOOT_RULE_Y; 2460 px panel default) */
#define FOOT_Y 2326
#define FOOT_RULE_Y 2296
#endif
#define CW 8                    /* font8 */
#ifndef DEV_DY                  /* developer build: everything under the DEVELOPER MODE title is DEV_DY px lower */
#define DEV_DY 0
#endif
#ifdef MORPHEUS_DEV                    /* new look (ui2.c): top ends at 560, breadcrumb at 588 */
#define Y_SUB 352
#define Y_TOP 322
#define BODY_Y 310
#else
#define Y_SUB (352 + DEV_DY)    /* subtitle */
#define Y_TOP (628 + DEV_DY)    /* first line of a screen body */
#define BODY_Y (603 + DEV_DY)   /* body clear from here */
#endif
#define B_SOON  256             /* state block: run-time SOON mask (u32) */
#ifdef MORPHEUS_MULTI
#define B_DESC(i) (264 + 8 * (i))       /* state block: description per menu item (const char *, 0 = the fixed text) */
#define B_ROMN  B_DESC(MENU_N)          /* state block: name of the active ROM (timer line) */
#define STORE 6
#define ROMSEL 1
#define B_DESC5 B_DESC(STORE)
#else
#define B_DESC5 264             /* state block: description of the storage item (const char *) */
#define STORE 5
#endif
#endif
