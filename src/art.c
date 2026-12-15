#include "art.h"
#include "epd.h"
#include "gfx.h"
#include <assert.h>

#ifndef __SDCC
#define __data
#define __bit uint8_t
#endif

static __code const int8_t sin64[64] = {
    0,    12,   25,   37,   49,   60,   71,   81,  90,  98,  106,  112,  117,  122,  125,  126,
    127,  126,  125,  122,  117,  112,  106,  98,  90,  81,  71,   60,   49,   37,   25,   12,
    0,    -12,  -25,  -37,  -49,  -60,  -71,  -81, -90, -98, -106, -112, -117, -122, -125, -126,
    -127, -126, -125, -122, -117, -112, -106, -98, -90, -81, -71,  -60,  -49,  -37,  -25,  -12,
};

#define isin(a) (sin64[(uint8_t)(a) & 63])

static __code const uint8_t bayer4[16] = {
    0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5,
};

// The generators work directly in panel coordinates (EPD_*, epd.h): there is
// no fixed design size, and no deployment rotation - the patterns are
// abstract. Composition anchors are panel fractions, texture periods stay in
// pixels.

#define CON_W 26
#define CON_H 20
static_assert(GFX_SCRATCH_SIZE >= CON_W * (CON_H + 2) + 1,
              "gfx_scratch too small for contour noise grid");

typedef struct
{
    uint8_t mode;
    union
    {
        struct
        {
            int16_t cr, ci;
            uint8_t step2, is_mandel, invert, band_mask;
        } jul;
        struct
        {
            uint8_t seed, is32, style, invert, mask;
        } tru;
    } u;
} art_state_t;

static __xdata art_state_t st;
static __data uint8_t row_b;
static __data uint8_t dither_off;
static __bit art_inv;

// Hot per-row/pixel workspace in internal RAM.
// Bytes 0..3 overlay fast.pr; *_init() must only keep per-row/pixel scratch there.
static __data union
{
    union
    {
        uint32_t w;
        uint8_t b[4];
    } pr;
    struct
    {
        uint8_t vf, prev_uh, prev_cls, pad; // bytes 0..3 overlay fast.pr
        uint8_t rb_m1, rb2;                // bytes 4..5: shared red band (wave_cls)
        uint16_t u_raw;                   // bytes 6..7
        uint16_t u_max;                   // bytes 8..9
        uint8_t fold_mask, k1, k2, ph1, ph2, ph3;
        uint8_t u, v;
        int8_t du;
        uint16_t v2;
    } kal;
    struct
    {
        int16_t zr, zi, cr, ci;
        union
        {
            int16_t zi0;
            uint16_t ci2;
        };
        uint16_t sq_in, zr2, zi2, r2;
        int16_t zr_walk;
    } jul;
    struct
    {
        uint16_t d1, d2, ry_sq, mry_sq, s2;
        uint8_t rx, mask, boff, ty, tx, h, flip, style, inv;
    } tru;
    struct
    {
        uint8_t fy, a, next_L, b; // bytes 0..3
        uint8_t rb_m1, rb2;       // bytes 4..5
        uint8_t style, freq;
        uint16_t row_off;
        uint8_t L, R, fx, t, col;
    } con;
    struct
    {
        uint8_t dy1, hx, prev_cls, dx0; // bytes 0..3
        uint8_t rb_m1, rb2;             // bytes 4..5
        uint8_t style, arms, f[2], cxy[4], pa;
        uint16_t dy_sq[2];
    } moi;
} fast;

static uint8_t rng8(void)
{
    uint8_t i = 8;
    do
    {
        uint8_t lsb = fast.pr.b[0] & 1;
        fast.pr.w >>= 1;
        if (lsb)
            fast.pr.b[3] ^= 0xA3;
    } while (--i);
    return fast.pr.b[0];
}

static void set_red_band(uint8_t rb)
{
    fast.kal.rb_m1 = rb - 1;
    fast.kal.rb2 = (uint8_t)((rb << 1) - 1);
}

static uint8_t wave_cls(int16_t val)
{
    if ((uint16_t)(val + fast.kal.rb_m1) < fast.kal.rb2)
        return 0x80;
    val += 248;
    return (val >= 0) ? (uint8_t)((uint16_t)val >> 5) : 0;
}

static uint8_t dither_bw(uint8_t cls)
{
    if (cls == 0x80)
        return GFX_RED;
    return (((cls > bayer4[dither_off]) ? 1 : 0) ^ art_inv) ? GFX_BLACK : GFX_WHITE;
}

// ---- Mode 0: Kaleidoscope --------------------------------------------------

static void kal_init(void)
{
    static __code const uint8_t masks[] = {0, 31, 63, 127};
    uint8_t r = rng8();
    fast.kal.fold_mask = masks[r & 3];
    fast.kal.k1 = 1 + ((r >> 2) & 3);
    fast.kal.k2 = 1 + ((r >> 4) & 3);
    art_inv = (r >> 6) & 1;
    fast.kal.ph1 = rng8() & 63;
    fast.kal.ph2 = rng8() & 63;
    fast.kal.ph3 = rng8() & 63;
    set_red_band(24 + (rng8() & 31));
}

static uint8_t p2_fold(uint16_t v, uint8_t m)
{
    uint8_t r = (uint8_t)(v & m);
    return (v & (uint16_t)(m + 1)) ? (uint8_t)(m - r) : r;
}

static void kal_row_begin(void)
{
    uint16_t y = epd_cur_row;
    uint16_t d = y >= (EPD_HEIGHT >> 1) ? y - (EPD_HEIGHT >> 1)
                                       : (EPD_HEIGHT >> 1) - y;
    uint8_t fm = fast.kal.fold_mask;
    uint8_t v = (uint8_t)d;
    if (d & 0x100)
        v = (uint8_t)~v; // mirror instead of truncating at 8 bits
    if (fm)
        v = p2_fold(d, fm);
    v >>= 1;
    fast.kal.vf = v;
    fast.kal.v2 = (uint16_t)v * v;
    fast.kal.prev_uh = 0xFF;
    fast.kal.u_max = (uint16_t)(EPD_WIDTH >> 1);
    fast.kal.u_raw = fast.kal.u_max;
    fast.kal.du = -1;
}

static uint8_t kal_pixel(void)
{
    uint8_t uh = (uint8_t)(fast.kal.u_raw >> 1);
    if (fast.kal.u_raw == 0)
        fast.kal.du = 1;
    else if (fast.kal.u_raw == fast.kal.u_max)
        fast.kal.du = -1;
    fast.kal.u_raw = (uint16_t)(fast.kal.u_raw + fast.kal.du);
    if (uh != fast.kal.prev_uh)
    {
        uint8_t fm = fast.kal.fold_mask;
        uint16_t r2;
        int16_t val;
        fast.kal.prev_uh = uh;
        fast.kal.u = fm ? p2_fold(uh, fm >> 1) : uh;
        fast.kal.v = fast.kal.vf;
        r2 = (uint16_t)fast.kal.u * fast.kal.u + fast.kal.v2;
        if (fast.kal.u < fast.kal.v)
        {
            uint8_t t = fast.kal.u;
            fast.kal.u = fast.kal.v;
            fast.kal.v = t;
        }
        val = isin((uint8_t)(fast.kal.u * fast.kal.k1 + fast.kal.v * fast.kal.k2 + fast.kal.ph1));
        val += isin((uint8_t)(fast.kal.v * fast.kal.k1 - fast.kal.u * fast.kal.k2 + fast.kal.ph2));
        val += isin((uint8_t)(r2 >> 4) + fast.kal.ph3);
        fast.kal.prev_cls = wave_cls(val);
    }
    return dither_bw(fast.kal.prev_cls);
}

// ---- Mode 1: Julia & Mandelbrot Fractals -----------------------------------

typedef struct
{
    int16_t re, im;
    uint8_t step;
} frac_spot_t;

static __code const frac_spot_t jul_spots[] = {
    {-3072, 650, 18}, {-492, 3031, 18},  {0, 4096, 18},   {-1580, 2660, 17},
    {1150, 2250, 17}, {-3280, -980, 18}, {-3060, 420, 4}, {-1950, 2650, 4},
};

static void jul_init(void)
{
    uint8_t r = rng8();
    uint8_t idx = r & 7;
    __code const frac_spot_t *sp = &jul_spots[idx];
    st.u.jul.is_mandel = (idx >= 6) ? 1 : 0;
    st.u.jul.step2 = (uint8_t)((((r >> 3) & 3) + sp->step) << 1);
    st.u.jul.invert = (r >> 5) & 1;
    st.u.jul.band_mask = 1 + ((r >> 6) & 1);
    st.u.jul.cr = (int8_t)rng8() + sp->re;
    st.u.jul.ci = (int8_t)rng8() + sp->im;
}

#define JUL_MAX_ITER 26

static uint16_t q12_sq(void)
{
    uint16_t v = (int16_t)fast.jul.sq_in < 0 ? -(int16_t)fast.jul.sq_in : fast.jul.sq_in;
    v <<= 2;
    {
        uint8_t vl = (uint8_t)v;
        uint8_t vh = (uint8_t)(v >> 8);
        return (uint16_t)vh * vh + (((uint16_t)vh * vl) >> 7);
    }
}

static uint8_t jul_pixel(void)
{
    uint8_t iter;

    if (st.u.jul.is_mandel)
    {
        fast.jul.cr = st.u.jul.cr + fast.jul.zr;
        fast.jul.sq_in = (uint16_t)(fast.jul.cr + 4096);
        if (q12_sq() + fast.jul.ci2 <= 256U)
            goto inside;
        fast.jul.zr = fast.jul.cr - 1024;
        fast.jul.sq_in = (uint16_t)fast.jul.zr;
        fast.jul.r2 = q12_sq() + fast.jul.ci2;
        if (fast.jul.r2 < 8192U)
        {
            fast.jul.zr2 = (uint16_t)(fast.jul.zr >> 1);
            fast.jul.sq_in = fast.jul.zr2;
            fast.jul.zi2 = q12_sq() + (fast.jul.ci2 >> 2);
            fast.jul.sq_in = fast.jul.r2 + fast.jul.zr2;
            if (q12_sq() <= fast.jul.zi2)
                goto inside;
        }
        fast.jul.zr = 0;
        fast.jul.zi = 0;
    }
    else
    {
        fast.jul.zi = fast.jul.zi0;
    }

    for (iter = 0; iter < JUL_MAX_ITER; iter++)
    {
        uint8_t bh = (uint8_t)((uint8_t)((uint16_t)fast.jul.zr >> 8) + 0x20) |
                     (uint8_t)((uint8_t)((uint16_t)fast.jul.zi >> 8) + 0x20);
        if (bh & 0xC0)
            break;
        fast.jul.sq_in = (uint16_t)fast.jul.zr;
        fast.jul.zr2 = q12_sq();
        fast.jul.sq_in = (uint16_t)fast.jul.zi;
        fast.jul.zi2 = q12_sq();
        fast.jul.r2 = fast.jul.zr2 + fast.jul.zi2;
        if (fast.jul.r2 > 16384U)
            break;
        fast.jul.sq_in = (uint16_t)(fast.jul.zr + fast.jul.zi);
        fast.jul.zi = (int16_t)q12_sq() - (int16_t)fast.jul.r2 + fast.jul.ci;
        fast.jul.zr = (int16_t)fast.jul.zr2 - (int16_t)fast.jul.zi2 + fast.jul.cr;
    }

    if (iter == JUL_MAX_ITER)
    {
    inside:
        return st.u.jul.invert ? GFX_WHITE : GFX_BLACK;
    }
    if (iter >= JUL_MAX_ITER - 6 || (iter & 3) == 3)
        return GFX_RED;
    return ((iter & st.u.jul.band_mask) ^ st.u.jul.invert) ? GFX_BLACK : GFX_WHITE;
}

static void jul_render_row(uint8_t want)
{
    uint8_t bx, k;

    if (epd_cur_row & 1)
        return;

    fast.jul.zi0 = ((int16_t)(epd_cur_row >> 1) - (int16_t)(EPD_HEIGHT >> 2)) *
                   (int16_t)st.u.jul.step2;
    if (st.u.jul.is_mandel)
    {
        fast.jul.ci = st.u.jul.ci + fast.jul.zi0;
        fast.jul.sq_in = (uint16_t)fast.jul.ci;
        fast.jul.ci2 = q12_sq();
    }
    else
    {
        fast.jul.cr = st.u.jul.cr;
        fast.jul.ci = st.u.jul.ci;
    }
    fast.jul.zr_walk = -(int16_t)((uint16_t)st.u.jul.step2 * (EPD_WIDTH >> 2));
    for (bx = 0; bx < EPD_ROW_BYTES; bx++)
    {
        row_b = 0;
        for (k = 4; k; k--, fast.jul.zr_walk += st.u.jul.step2)
        {
            uint8_t c;
            fast.jul.zr = fast.jul.zr_walk;
            c = jul_pixel();
            row_b <<= 2;
            if (c == want)
                row_b |= 3;
        }
        epd_row_buf[bx] = row_b;
    }
}

// ---- Mode 2: Truchet Tiles -------------------------------------------------

typedef struct
{
    uint16_t lo, span;
} tru_band_t;

static __code const tru_band_t tru_bands[4] = {
    {196, 128},
    {100, 384},
    {900, 256},
    {676, 768},
};

static void tru_init(void)
{
    uint8_t r = rng8();
    st.u.tru.seed = fast.pr.b[0];
    st.u.tru.is32 = r & 1;
    st.u.tru.style = (r >> 1) & 1;
    st.u.tru.invert = (r >> 2) & 1;
    st.u.tru.mask = st.u.tru.is32 ? 31 : 15;
}

static uint8_t tru_band(uint8_t is_b6)
{
    __code const tru_band_t *tb = &tru_bands[fast.tru.boff + is_b6];
    uint16_t lo = tb->lo;
    uint16_t sp = tb->span;
    if ((uint16_t)(fast.tru.d1 - lo) <= sp || (uint16_t)(fast.tru.d2 - lo) <= sp)
        return 1;
    return 0;
}

static void tru_row_begin(void)
{
    uint16_t y = epd_cur_row;
    uint8_t ry, a, b;
    fast.tru.mask = st.u.tru.mask;
    fast.tru.style = st.u.tru.style;
    fast.tru.inv = st.u.tru.invert;
    fast.tru.ty = (uint8_t)(y >> 4);
    if (st.u.tru.is32)
    {
        fast.tru.s2 = 1024;
        fast.tru.boff = 2;
        fast.tru.ty >>= 1;
    }
    else
    {
        fast.tru.s2 = 256;
        fast.tru.boff = 0;
    }
    ry = (uint8_t)y & fast.tru.mask;
    a = (uint8_t)((ry << 1) + 1);
    b = (uint8_t)(((fast.tru.mask - ry) << 1) + 1);
    fast.tru.ry_sq = (uint16_t)a * a;
    fast.tru.mry_sq = (uint16_t)b * b;
    fast.tru.tx = 0;
    fast.tru.rx = 0xFF;
}

static void tru_tile_next(void)
{
    fast.tru.h = st.u.tru.seed ^ (uint8_t)(fast.tru.tx * 73) ^ (uint8_t)(fast.tru.ty * 151);
    fast.tru.h = (uint8_t)((fast.tru.h * 197U) >> 4) ^ fast.tru.h;
    fast.tru.flip = fast.tru.h & 1;
    fast.tru.rx = fast.tru.flip ? fast.tru.mask : 0;
    fast.tru.tx++;
}

static uint8_t tru_pixel_next(void)
{
    uint8_t rx, a, b, k;
    if (fast.tru.rx > fast.tru.mask)
        tru_tile_next();
    rx = fast.tru.rx;
    a = (uint8_t)((rx << 1) + 1);
    b = (uint8_t)(((fast.tru.mask - rx) << 1) + 1);

    if (fast.tru.flip)
        fast.tru.rx--;
    else
        fast.tru.rx++;

    fast.tru.d1 = (uint16_t)a * a + fast.tru.ry_sq;
    fast.tru.d2 = (uint16_t)b * b + fast.tru.mry_sq;

    if (tru_band(0))
        return (fast.tru.style || (fast.tru.h & 2)) ? GFX_RED : GFX_BLACK;
    if (fast.tru.style)
        return (tru_band(1) ^ fast.tru.inv) ? GFX_BLACK : GFX_WHITE;

    k = (fast.tru.d1 < fast.tru.s2 || fast.tru.d2 < fast.tru.s2) ? 1 : 0;
    k ^= ((fast.tru.tx - 1) + fast.tru.ty) & 1;
    k ^= fast.tru.flip;
    k ^= fast.tru.inv;
    return k ? GFX_BLACK : GFX_WHITE;
}

// ---- Mode 3: Value-Noise Contours & Marble (shared gfx_scratch buffer) ---

static void con_pass(uint8_t step)
{
    uint16_t i = CON_W * (CON_H + 1);
    __xdata uint8_t *g = gfx_scratch;
    for (; i; i--, g++)
        *g = ((uint16_t)g[0] + g[step]) >> 1;
}

static void con_init(void)
{
    uint8_t r = rng8();
    uint16_t i;

    fast.con.style = r & 3;
    fast.con.freq = 2 + ((r >> 2) & 3);
    art_inv = (r >> 4) & 1;
    set_red_band((uint8_t)(20 + ((rng8() & 7) << 1)));

    {
        __xdata uint8_t *g = gfx_scratch;
        for (i = CON_W * (CON_H + 2) + 1; i; i--, g++)
            *g = -(uint8_t)(rng8() & 1);
    }

    con_pass(1);
    con_pass(CON_W);
    con_pass(1);
    con_pass(CON_W);
}

static uint8_t con_lerp(void)
{
    return (uint8_t)(((uint16_t)fast.con.a * (uint8_t)(16 - fast.con.t) +
                      (uint16_t)fast.con.b * fast.con.t) >>
                     4);
}

static uint8_t con_vlerp(void)
{
    __xdata const uint8_t *p = &gfx_scratch[fast.con.row_off + fast.con.col];
    if (++fast.con.col == CON_W)
        fast.con.col = 0; // the noise grid is CON_W columns wide
    fast.con.a = p[0];
    fast.con.b = p[CON_W];
    fast.con.t = fast.con.fy;
    return con_lerp();
}

static void con_row_begin(void)
{
    uint16_t cy = epd_cur_row >> 4;
    while (cy >= CON_H)
        cy = (uint16_t)(cy - CON_H); // the noise grid is CON_H rows high
    fast.con.row_off = cy * CON_W;
    fast.con.fy = (uint8_t)epd_cur_row & 15;
    fast.con.col = 0;
    fast.con.next_L = con_vlerp();
    fast.con.fx = 16;
}

static uint8_t con_pixel_next(void)
{
    uint8_t val, cls;
    if (fast.con.fx == 16)
    {
        fast.con.L = fast.con.next_L;
        fast.con.R = con_vlerp();
        fast.con.next_L = fast.con.R;
        fast.con.fx = 0;
    }
    fast.con.a = fast.con.L;
    fast.con.b = fast.con.R;
    fast.con.t = fast.con.fx++;
    val = con_lerp();

    if (fast.con.style == 1)
    {
        uint8_t b = (uint8_t)(val * fast.con.freq);
        return dither_bw((b < 28) ? 0x80 : ((b & 63) < 10) ? 16 : (val >> 4));
    }
    cls = wave_cls(isin((uint8_t)(val >> 2) * fast.con.freq) << 1);
    if (fast.con.style == 2 && cls != 0x80)
        cls = (cls >= 8) ? 16 : 0;
    return dither_bw(cls);
}

// ---- Mode 4: Circular Fresnel Moire & Starburst ---------------------------

#define UDIFF(a, b) ((a) > (b) ? (uint8_t)((a) - (b)) : (uint8_t)((b) - (a)))

static void moi_init(void)
{
    static __code const uint8_t off[4] = {45, 95, 30, 45};
    uint8_t r = rng8();
    uint8_t r2 = rng8();
    uint8_t i;
    fast.moi.style = r % 3;
    fast.moi.f[0] = 1 + ((r >> 2) & 1);
    fast.moi.f[1] = 1 + ((r >> 4) & 1);
    art_inv = (r >> 6) & 1;
    fast.moi.arms = 2 + ((r2 & 3) * 2);
    set_red_band(12 + ((r2 >> 4) & 7));
    for (i = 0; i < 4; i++)
        fast.moi.cxy[i] = off[i] + (rng8() & 63);
}

static void moi_row_begin(void)
{
    uint16_t h = epd_cur_row >> 1;
    uint8_t hy = (uint8_t)h;
    if (h & 0x100)
        hy = (uint8_t)~hy; // mirror instead of truncating at 8 bits
    uint8_t dy2 = UDIFF(hy, fast.moi.cxy[3]);
    fast.moi.dy1 = UDIFF(hy, fast.moi.cxy[2]);
    fast.moi.dy_sq[0] = (uint16_t)fast.moi.dy1 * fast.moi.dy1;
    fast.moi.dy_sq[1] = (uint16_t)dy2 * dy2;
    fast.moi.hx = 0;
}

static uint8_t moi_p(uint8_t i)
{
    uint8_t dx = UDIFF(fast.moi.hx, fast.moi.cxy[i]);
    fast.moi.dx0 = dx;
    return (uint8_t)((((uint16_t)dx * dx + fast.moi.dy_sq[i]) >> 6) * fast.moi.f[i]);
}

static uint8_t moi_ang(void)
{
    uint8_t a = fast.moi.dx0, b = fast.moi.dy1;
    if (a < b)
        return (uint8_t)(32 - (uint8_t)(((uint16_t)a << 4) / b));
    return a ? (uint8_t)(((uint16_t)b << 4) / a) : 0;
}

static uint8_t moi_pixel(void)
{
    if (!(dither_off & 1))
    {
        uint8_t pb;
        fast.moi.pa = moi_p(0);
        if (fast.moi.style == 1)
        {
            pb = (uint8_t)(16 + moi_ang() * fast.moi.arms);
        }
        else
        {
            pb = moi_p(1);
            if (fast.moi.style == 2)
            {
                pb ^= fast.moi.pa;
                fast.moi.pa = pb;
            }
        }
        fast.moi.hx++;
        fast.moi.prev_cls = wave_cls(isin(fast.moi.pa) + isin(pb));
    }
    return dither_bw(fast.moi.prev_cls);
}

void art_init(uint8_t mode, uint32_t seed)
{
    uint8_t i;
    fast.pr.w = seed;
    if (!fast.pr.w)
        fast.pr.w = 0xCAFEBABEUL;
    for (i = 0; i < 15; i++)
        rng8();
    if (mode >= ART_COUNT)
        mode = rng8() % ART_COUNT;
    st.mode = mode;

    switch (mode)
    {
    case ART_KALEIDO:
        kal_init();
        break;
    case ART_JULIA:
        jul_init();
        break;
    case ART_TRUCHET:
        tru_init();
        break;
    case ART_CONTOUR:
        con_init();
        break;
    default:
        moi_init();
        break;
    }
}

static uint8_t art_pixel(void)
{
    switch (st.mode)
    {
    case ART_KALEIDO:
        return kal_pixel();
    case ART_TRUCHET:
        return tru_pixel_next();
    case ART_CONTOUR:
        return con_pixel_next();
    default:
        return moi_pixel();
    }
}

void art_render_row(void)
{
    uint8_t want = epd_cur_plane + 1;
    uint8_t bx, i;
    uint8_t y4 = (uint8_t)((epd_cur_row & 3) << 2);

    switch (st.mode)
    {
    case ART_JULIA:
        jul_render_row(want);
        return;
    case ART_KALEIDO:
        kal_row_begin();
        break;
    case ART_TRUCHET:
        tru_row_begin();
        break;
    case ART_CONTOUR:
        con_row_begin();
        break;
    default:
        moi_row_begin();
        break;
    }

    for (bx = 0; bx < EPD_ROW_BYTES; bx++)
    {
        row_b = 0;
        for (i = 0; i < 8; i++)
        {
            dither_off = y4 | (i & 3);
            row_b <<= 1;
            if (art_pixel() == want)
                row_b |= 1;
        }
        epd_row_buf[bx] = row_b;
    }
}
