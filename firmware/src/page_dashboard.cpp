// ============================================================================
//  page_dashboard.cpp  --  PAGE 0: "CLAUDE USAGE" HUD (renderDashboard)
//
//  Claude-branded usage monitor: warm near-black backdrop + Claude's signature
//  coral/clay accent + cream numerals (matches claude.ai's look). The gauge's
//  mascot is a coral Clawd CHOMPING money -- the faster you burn ($/hr), the
//  faster it chews. Layout ports dashboard_push.py; only the palette + title
//  changed (page-local DASH_* colors; the shared C_* stay for the RPG page).
//
//  Byte order: DASH_*/C_* are already byte-swapped (swrgb); Canvas writes them
//  verbatim. NEVER swap at draw time.
// ============================================================================
#include "pages.h"
#include "pages_internal.h"
#include <string.h>
#include <stdio.h>

// ---------------------------------------------------------------------------
//  Claude-brand palette (page-local; coral on warm dark, per claude.ai).
// ---------------------------------------------------------------------------
static constexpr uint16_t DASH_CORAL = swrgb(0xD9, 0x77, 0x57);  // Claude clay/coral accent
static constexpr uint16_t DASH_PEACH = swrgb(0xE8, 0xA0, 0x7E);  // lighter coral (window bar)
static constexpr uint16_t DASH_CREAM = swrgb(0xF0, 0xEE, 0xE6);  // Anthropic cream (numerals)
static constexpr uint16_t DASH_BG    = swrgb(0x1A, 0x15, 0x12);  // warm near-black backdrop
static constexpr uint16_t DASH_GRID  = swrgb(0x2B, 0x22, 0x1C);  // warm subtle grid
static constexpr uint16_t DASH_DIM   = swrgb(0x40, 0x30, 0x28);  // dim warm (bar tracks / dividers)
static constexpr uint16_t DASH_GREY  = swrgb(0x9A, 0x88, 0x7C);  // warm muted grey (labels)

// ---------------------------------------------------------------------------
//  Money-eating Clawd: coral mascot chomps $ bills in the gauge; burn $/hr sets
//  the chew speed + bill density. Two frames (mouth closed / open) + bill pool.
// ---------------------------------------------------------------------------
static const char* const CHOMP_CLOSED[10] = {
    ".oo.......oo.",
    ".o.........o.",
    "..#########..",
    ".###########.",
    "####W###W####",
    "####B###B####",
    ".###BBBBB###.",   // mouth: shut (thin)
    "..#########..",
    "..o..o.o..o..",
    ".o..o...o..o.",
};
static const char* const CHOMP_OPEN[10] = {
    ".oo.......oo.",
    ".o.........o.",
    "..#########..",
    ".###########.",
    "####W###W####",
    "####B###B####",
    ".##BBBBBBB##.",   // mouth: agape (chomp!)
    "..#BBBBBBB#..",
    "..o.o.o.o.o..",
    ".o..o...o..o.",
};
struct Bill { int16_t x, y; uint8_t alive; };
static Bill s_bills[6];
static bool s_billsInit = false;

// ---------------------------------------------------------------------------
//  file-local helpers
// ---------------------------------------------------------------------------
static void drawGrid(Canvas& fb) {
    fb.fill(DASH_BG);
    for (int x = 0; x < W; x += GRID_STEP) fb.vline(x, 0, H, DASH_GRID);
    for (int y = 0; y < H; y += GRID_STEP) fb.hline(0, y, W, DASH_GRID);
}

static void fmtTok(uint32_t t, char* out, size_t n) {
    if (t >= 1000000000UL) snprintf(out, n, "%.2fB", (double)t / 1000000000.0);
    else                   snprintf(out, n, "%.1fM", (double)t / 1000000.0);
}

static void fmtTok64(uint64_t t, char* out, size_t n) {
    if (t >= 1000000000ULL) snprintf(out, n, "%.1fB", (double)t / 1e9);
    else                    snprintf(out, n, "%.0fM", (double)t / 1e6);
}

static void fmtToday(float v, char* out, size_t n) {
    snprintf(out, n, "%g", (double)v);
}

// sys_row: aligned bar; coral base that turns AMBER >= SYS_WARN / RED >= SYS_CRIT.
static void sysRow(Canvas& fb, int y, const char* label, int val, const char* extra) {
    fb.txt(label, 6, y, 1, DASH_GREY);
    fb.rect(SYSBAR_X, y - 1, SYSBAR_W, 9, DASH_DIM);
    if (val < 0) {
        fb.txt("--", SYSBAR_X + SYSBAR_W + 8, y, 1, DASH_GREY);
        return;
    }
    uint16_t col = (val < SYS_WARN) ? DASH_CORAL : (val < SYS_CRIT ? C_AMBER : C_RED);
    int fw = (SYSBAR_W - 2) * val / 100;
    if (fw > 0) fb.fillRect(SYSBAR_X + 1, y, fw, 7, col);
    char pct[8];
    snprintf(pct, sizeof(pct), "%3d%%", val);
    fb.txt(pct, SYSBAR_X + SYSBAR_W + 8, y, 1, DASH_CREAM);
    if (extra && extra[0]) fb.txt(extra, SYSBAR_X + SYSBAR_W + 44, y, 1, DASH_GREY);
}

// ---------------------------------------------------------------------------
//  buildDashboardStatic(): the whole static HUD layer (crab stamped per-frame).
// ---------------------------------------------------------------------------
static void buildDashboardStatic(Canvas& fb, const SharedState& s) {
    const bool fresh = stateIsFresh(s);
    const bool stale = stateIsStale(s);
    const bool dim   = !fresh;

    drawGrid(fb);

    // header
    fb.fillRect(0, 0, 6, 18, DASH_CORAL);
    fb.txt("CLAUDE USAGE", 12, 3, 2, DASH_CORAL);
    if (s.hasToday) {
        char td[24];
        fmtToday(s.today, td, sizeof(td));
        char line[26];
        snprintf(line, sizeof(line), "$%s", td);
        fb.txt("TODAY", 236, 1, 1, DASH_GREY);
        fb.txt(line, 236, 10, 1, DASH_CREAM);
    }
    fb.hline(0, 20, W, DASH_DIM);

    // ---- burn-rate radial gauge ----
    float burn = s.burn;
    float gratio = burn / BURN_MAX;
    if (gratio > 1.0f) gratio = 1.0f;
    fb.gauge(GAUGE_CX, GAUGE_CY, GAUGE_ORR, GAUGE_IRR, gratio, dim);
    if (dim) {
        fb.txtc("IDLE", GAUGE_CX, GAUGE_CY - 7, 2, C_AMBER);
    } else {
        char bt[12];
        snprintf(bt, sizeof(bt), "$%d", (int)burn);
        fb.txtc(bt, GAUGE_CX, GAUGE_CY - 10, 2, DASH_CREAM);
        fb.txtc("$/hr", GAUGE_CX, GAUGE_CY + 6, 1, DASH_GREY);
    }

    // ---- right panel: SPEND / TOKENS / WINDOW / models ----
    const int px = 100;
    fb.txt("SPEND / 5H WINDOW", px, 24, 1, DASH_GREY);

    char cost[16];
    snprintf(cost, sizeof(cost), "$%.2f", (double)s.cost);
    int cscale = (strlen(cost) <= 7) ? 3 : 2;
    fb.txt(cost, px, 34, cscale, dim ? DASH_GREY : DASH_CREAM);

    fb.txt("TOKENS 5H", px, 62, 1, DASH_GREY);
    float tratio = (float)s.tok / (float)TOK_MAX;
    fb.glowBar(px, 71, 212, 9, tratio, dim ? DASH_DIM : DASH_CORAL);
    char tok[16];
    fmtTok(s.tok, tok, sizeof(tok));
    fb.txt(tok, px, 82, 1, dim ? DASH_GREY : DASH_CREAM);
    fb.txt(s.models, px + 70, 82, 1, DASH_CORAL);

    // ---- WEEK total + Fable 5 rollup (compact line) ----
    {
        char wb[16], fbk[16];
        fmtTok64(s.wtok, wb, sizeof(wb));
        fmtTok64(s.ftok, fbk, sizeof(fbk));
        fb.txt("WEEK", px, 92, 1, DASH_GREY);
        fb.txt(wb, px + 40, 92, 1, DASH_CREAM);
        fb.txt("F5", px + 104, 92, 1, DASH_CORAL);
        fb.txt(fbk, px + 124, 92, 1, DASH_CREAM);
    }

    if (fresh) {
        int rem = s.rem;
        int remc = rem < 0 ? 0 : (rem > WINDOW_MIN ? WINDOW_MIN : rem);
        float wratio = (float)(WINDOW_MIN - remc) / (float)WINDOW_MIN;
        fb.glowBar(px, 103, 212, 4, wratio, DASH_PEACH);
        int rr = rem < 0 ? 0 : rem;
        char win[32];
        snprintf(win, sizeof(win), "%dh%02dm left in window", rr / 60, rr % 60);
        fb.txt(win, px, 110, 1, DASH_GREY);
    } else {
        fb.txt("window closed", px, 110, 1, DASH_GREY);
    }
    if (stale) fb.txt("OFFLINE", 262, 2, 1, C_RED);

    // ---- system strip ----
    fb.hline(0, 119, W, DASH_DIM);
    fb.txt("SYSTEM", 6, 121, 1, DASH_CORAL);

    char gtxt[8];
    const char* gextra = nullptr;
    if (s.gtemp > 0) {
        snprintf(gtxt, sizeof(gtxt), "%dC", s.gtemp);
        gextra = gtxt;
    }
    sysRow(fb, 132, "CPU",  s.cpu,  nullptr);
    sysRow(fb, 142, "GPU",  s.gpu,  gextra);
    sysRow(fb, 152, "RAM",  s.ram,  nullptr);
    sysRow(fb, 162, "VRAM", s.vram, nullptr);
}

// ---------------------------------------------------------------------------
//  renderDashboard() -- rebuild-if-dirty, copy base -> work, stamp eating Clawd.
// ---------------------------------------------------------------------------
void renderDashboard(Canvas& work, const SharedState& s, uint32_t frame) {
    Canvas& base = pagesBase();

    if (pagesDirty()) {
        buildDashboardStatic(base, s);
        pagesClearDirty();
    }

    memcpy(work.buf, base.buf, (size_t)work.w * (size_t)work.h * sizeof(uint16_t));

    // ---- money-eating Clawd in the gauge: burn $/hr drives the chomp ----------
    if (!s_billsInit) { for (int i = 0; i < 6; i++) s_bills[i].alive = 0; s_billsInit = true; }

    const bool  dim  = !stateIsFresh(s);
    const float burn = s.burn < 0.0f ? 0.0f : s.burn;
    const int   cx0  = GAUGE_CX - 13;
    const int   cy0  = 88;
    const int   mouthX = cx0 + 10;
    const int   mouthY = cy0 + 13;

    if (dim) {
        for (int i = 0; i < 6; i++) s_bills[i].alive = 0;
        work.drawSprite(CHOMP_CLOSED, 10, cx0, cy0, 2, DASH_CORAL);
    } else {
        int cp = 9 - (int)(burn / 22.0f); if (cp < 2) cp = 2; if (cp > 9) cp = 9;
        const bool open = ((frame / cp) % 2) == 0;

        int sr = 11 - (int)(burn / 16.0f); if (sr < 2) sr = 2; if (sr > 11) sr = 11;
        if ((frame % sr) == 0) {
            for (int i = 0; i < 6; i++) if (!s_bills[i].alive) {
                s_bills[i].alive = 1;
                s_bills[i].x = cx0 + 46;
                s_bills[i].y = mouthY - 4 + (int)((frame / sr) % 3);
                break;
            }
        }
        int bspd = 2 + (int)(burn / 60.0f); if (bspd > 5) bspd = 5;

        for (int i = 0; i < 6; i++) if (s_bills[i].alive) {
            s_bills[i].x -= bspd;
            if (s_bills[i].x <= mouthX) s_bills[i].alive = 0;
            else work.txt("$", s_bills[i].x, s_bills[i].y, 1, C_GREEN);
        }

        work.drawSprite(open ? CHOMP_OPEN : CHOMP_CLOSED, 10, cx0, cy0, 2, DASH_CORAL);

        if (!open && (frame % cp) == 0) {
            work.pixel(mouthX + 3, mouthY,     C_AMBER);
            work.pixel(mouthX + 1, mouthY - 2, C_GREEN);
        }
    }
}
