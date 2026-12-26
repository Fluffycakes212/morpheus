/* Morpheus drawing primitives (asm, build_morpheus.py chunk B) and menu state, for C screens.
 * They read the state block through x28 (the menu's frame): everything here is compiled with -ffixed-x28 and only
 * draws when called from the menu (menu_open / menu_probe). Addresses: build_morpheus writes <image>.syms.json. */
#ifndef MORPHEUS_UI_H
#define MORPHEUS_UI_H
#include "../lk.h"

void m_fill(int x, int y, int w, int h, int c);
void m_box(int x, int y, int w, int h, int c);
int m_text(int x, int y, const char *s, int scale, int c, int spacing);   /* -> end x */
void m_header(void);            /* clear screen, title, chips (slot + battery from the menu's info) */
void m_flush(void);

/* palette indices (morpheus_layout.PAL) */
enum { C_BG, C_TITLE, C_DEPTH, C_FRAME, C_SUB, C_ITEM, C_LABEL, C_BLUE, C_RED, C_SOON, C_OK, C_WARN, C_FAIL, C_INFO,
       C_WHITE, C_BATT };
#define SCR_W 1080
#ifndef FOOT_Y                  /* footer text / rule y (device file FOOT_Y, FOOT_RULE_Y; 2460 px panel default) */
#define FOOT_Y 2326
#define FOOT_RULE_Y 2296
#endif
#define CW 8                    /* font8 */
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
