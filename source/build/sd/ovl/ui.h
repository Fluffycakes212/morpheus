/* Morpheus drawing primitives */
#ifndef MORPHEUS_UI_H
#define MORPHEUS_UI_H
#include "../lk.h"

void m_fill(int x, int y, int w, int h, int c);
void m_box(int x, int y, int w, int h, int c);
int m_text(int x, int y, const char *s, int scale, int c, int spacing);   /* -> end x */
void m_header(void);            /* clear screen, title, chips */
void m_flush(void);

/* palette indices */
enum { C_BG, C_TITLE, C_DEPTH, C_FRAME, C_SUB, C_ITEM, C_LABEL, C_BLUE, C_RED, C_SOON, C_OK, C_WARN, C_FAIL, C_INFO,
       C_WHITE, C_BATT };
#define SCR_W 1080
#define CW 8                    /* font8 */
#define B_SOON  256             /* state block: run-time SOON mask */
#define B_DESC5 264             /* state block: description of the storage item */
#define STORE 5
#endif
