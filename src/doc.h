/* A message laid out for the page: Markdown turned into rows of positioned text. */
#ifndef INK_DOC_H
#define INK_DOC_H

#include "gfx.h"
#include "common.h"

enum { SG_SLANT = 1, SG_STRIKE = 2, SG_UNDER = 4, SG_CHIP = 8, SG_BOX0 = 16, SG_BOX1 = 32 };
typedef struct {
    float x, y, w;       /* x from the column's left edge, y the baseline from the row's top */
    float size;
    uint32_t off;        /* into the arena */
    uint16_t len;
    uint8_t font, gray, flags;
    int16_t link;        /* 1-based index into links, 0 for none */
} Seg;

enum { RK_TEXT, RK_GAP, RK_RULE, RK_CODE, RK_TROW };
enum { RF_FIRST = 1, RF_LAST = 2, RF_KEEP = 4, RF_RULE_INK = 8, RF_RULE_LIGHT = 16 };
typedef struct {
    float h;
    float x0, x1;        /* background extent (code) or rule extent (tables) */
    float qx;            /* where the first quote bar stands */
    int seg0, nseg;
    uint8_t kind, quote, flags;
} Row;

typedef struct {
    Row *rows;
    int nrows, crows;
    Seg *segs;
    int nsegs, csegs;
    Buf arena;
    char **links;
    int nlinks;
} Doc;

typedef struct {
    float size;          /* body text, px */
    int gray;            /* text tone, 0 for ink */
    int plain;           /* no Markdown: what a person typed */
    int streaming;       /* still arriving: an unclosed ** or ``` is on its way to being closed */
    float line;          /* line height as a multiple of the size; 0 for 1.5 */
    int justify;         /* paragraphs set flush on both sides */
    float code;          /* code size as a multiple of the body's; 0 for 0.78 */
    int code_plain;      /* no shading of comments, strings and keywords */
} DocStyle;

void  doc_layout(Doc *d, const char *src, float width, const DocStyle *ds);
void  doc_free(Doc *d);
float doc_row_right(const Doc *d, int row);   /* right edge of the row's text */
typedef void (*LinkHit)(double x, double y, double w, double h, const char *url);
void  doc_draw_row(cairo_t *cr, const Doc *d, int row, double x, double y, LinkHit hit);

#endif
