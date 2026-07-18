// ============================================================================
//  pages_internal.h  --  shared internals across the split page files
//
//  pages.h is the PUBLIC page interface (renderDashboard / renderGame /
//  pagesInit / pagesMarkDirty / drawBorderFlash). Because the implementation is
//  split across page_dashboard.cpp and page_game.cpp, both need to reach the ONE
//  shared static "base" layer + the ONE shared dirty flag that the MicroPython
//  source keeps as module globals (fb_base / dirty).
//
//  These three accessors ARE the shared surface. Their storage + pagesInit() /
//  pagesMarkDirty() / drawBorderFlash() are defined in the pages common unit
//  (the file that owns the base-canvas lifecycle). page_dashboard.cpp and
//  page_game.cpp only USE them here.
//
//  Everything else each page needs (drawGrid, number formatters, sprite arrays)
//  is file-local `static` in each page unit -- duplicated by design, no ODR
//  coupling, exactly matching how build()/build_game() shared only fb_base+dirty.
// ============================================================================
#pragma once
#include "display.h"

// The shared static "base" layer (== MicroPython fb_base). Allocated in PSRAM by
// pagesInit(). Both page builders rebuild INTO this when dirty; renderX() then
// memcpy's base -> work and stamps per-frame animation.
Canvas& pagesBase();

// The shared dirty flag (== MicroPython `dirty`). True => the static base layer
// must be rebuilt for the current page before compositing this frame.
bool pagesDirty();

// Clear the dirty flag after a rebuild.
void pagesClearDirty();
