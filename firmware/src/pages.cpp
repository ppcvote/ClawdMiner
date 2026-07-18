// ============================================================================
//  pages.cpp  --  the "pages common unit": owns the shared static base layer +
//  dirty flag (== MicroPython fb_base / dirty), and the page-switch border flash.
//  page_dashboard.cpp and page_game.cpp reach these via pages_internal.h.
// ============================================================================
#include "pages.h"
#include "pages_internal.h"
#include "config.h"

static Canvas        s_base;
static volatile bool s_dirty = true;
static bool          s_ready = false;

bool pagesInit() {
    if (!canvasAlloc(s_base, W, H)) return false;
    s_ready = true;
    s_dirty = true;
    return true;
}

void pagesMarkDirty() { s_dirty = true; }

Canvas& pagesBase() { return s_base; }

bool pagesDirty() { return s_dirty; }

void pagesClearDirty() { s_dirty = false; }

void drawBorderFlash(Canvas& work, uint16_t color) {
    work.rect(0, 0, W, H, color);
    work.rect(1, 1, W - 2, H - 2, color);
}
