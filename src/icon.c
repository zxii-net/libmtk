/*
 * This file is part of libmtk.
 * Copyright (C) 2026 Martin Lind
 *
 * SPDX-License-Identifier: LGPL-2.1-only
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License version 2.1 as published by the Free Software Foundation
 * (no later version applies).
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 */

/*
 * Window icons.  mtk_app_set_icon() finds an icon's PNGs in the
 * hicolor icon theme (or reads one PNG file), makes the sizes window
 * managers draw, and gives every window the result as EWMH
 * _NET_WM_ICON.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <X11/Xatom.h>
#include <png.h>

#include "internal.h"

/* The sizes handed to the window manager (taskbars and title bars use
 * 16-48, task switchers up to 128).  Larger ones would only make the
 * property bigger. */
static const int icon_sizes[] = {16, 24, 32, 48, 64, 128};
enum { NICON_SIZES = sizeof(icon_sizes) / sizeof(icon_sizes[0]) };

/* hicolor's fixed-size directories, searched for source images */
static const int theme_sizes[] = {16,  22,  24,  32,  36,  48, 64,
                                  72,  96,  128, 192, 256, 512};
enum { NTHEME_SIZES = sizeof(theme_sizes) / sizeof(theme_sizes[0]) };

enum { MAX_PNG_SIDE = 1024 }; /* larger files are not icons */

/* premultiplied ARGB32, like every other libmtk pixel buffer */
typedef struct IconImg {
    int w, h;
    uint32_t *px;
} IconImg;

/* ------------------------------------------------------------- loading */

static uint32_t premul(unsigned c, unsigned a)
{
    return (c * a + 127) / 255;
}

static bool load_png(const char *path, IconImg *out)
{
    png_image im = {.version = PNG_IMAGE_VERSION};
    if (!png_image_begin_read_from_file(&im, path))
        return false; /* libpng has freed what it allocated */
    if (im.width < 1 || im.height < 1 || im.width > MAX_PNG_SIDE ||
        im.height > MAX_PNG_SIDE) {
        png_image_free(&im);
        return false;
    }
    im.format = PNG_FORMAT_RGBA; /* 8-bit, straight alpha */
    size_t n = (size_t)im.width * im.height;
    unsigned char *rgba = malloc(n * 4);
    uint32_t *px = malloc(n * sizeof(*px));
    if (!rgba || !px ||
        !png_image_finish_read(&im, nullptr, rgba, 0, nullptr)) {
        png_image_free(&im); /* harmless when libpng already did */
        free(rgba);
        free(px);
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        const unsigned char *p = rgba + 4 * i;
        unsigned a = p[3];
        px[i] = (uint32_t)a << 24 | premul(p[0], a) << 16 |
                premul(p[1], a) << 8 | premul(p[2], a);
    }
    free(rgba);
    *out = (IconImg){(int)im.width, (int)im.height, px};
    return true;
}

static bool is_file(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

/* ------------------------------------------------------------- scaling */

static double dmin(double a, double b) { return a < b ? a : b; }
static double dmax(double a, double b) { return a > b ? a : b; }

/* Area-average src down to dw x dh: each target pixel is the mean of
 * the source area it covers, partial pixels weighted by coverage.
 * Valid on premultiplied pixels only. */
static IconImg scale_down(const IconImg *src, int dw, int dh)
{
    IconImg dst = {dw, dh, malloc((size_t)dw * dh * sizeof(uint32_t))};
    if (!dst.px)
        return dst;
    double fx = (double)src->w / dw, fy = (double)src->h / dh;
    for (int ty = 0; ty < dh; ty++) {
        double y0 = ty * fy, y1 = y0 + fy;
        for (int tx = 0; tx < dw; tx++) {
            double x0 = tx * fx, x1 = x0 + fx;
            double acc[4] = {0}, wsum = 0;
            for (int y = (int)y0; y < src->h && y < y1; y++) {
                double wy = dmin(y + 1, y1) - dmax(y, y0);
                for (int x = (int)x0; x < src->w && x < x1; x++) {
                    double w = wy * (dmin(x + 1, x1) - dmax(x, x0));
                    uint32_t p = src->px[(size_t)y * src->w + x];
                    for (int c = 0; c < 4; c++)
                        acc[c] += w * (p >> (24 - 8 * c) & 0xff);
                    wsum += w;
                }
            }
            uint32_t p = 0;
            for (int c = 0; c < 4; c++)
                p |= (uint32_t)(acc[c] / wsum + 0.5) << (24 - 8 * c);
            dst.px[(size_t)ty * dw + tx] = p;
        }
    }
    return dst;
}

/* src scaled so its longer side is `side` (never enlarged) */
static IconImg scale_to_side(const IconImg *src, int side)
{
    int w = side, h = side;
    if (src->w > src->h)
        h = (src->h * side + src->w / 2) / src->w;
    else if (src->h > src->w)
        w = (src->w * side + src->h / 2) / src->h;
    return scale_down(src, w < 1 ? 1 : w, h < 1 ? 1 : h);
}

/* ------------------------------------------------- the property value */

typedef struct IconData {
    unsigned long *v; /* width, height, pixels; per image */
    int n, cap;
} IconData;

/* Append one image in _NET_WM_ICON's format: straight (not
 * premultiplied) ARGB, one pixel per long even where long is 64 bits
 * (Xlib's convention for format-32 properties). */
static bool icon_add(IconData *d, const IconImg *img)
{
    if (!img->px)
        return false;
    int need = 2 + img->w * img->h;
    if (d->n + need > d->cap) {
        int cap = d->cap ? d->cap * 2 : 4096;
        while (cap < d->n + need)
            cap *= 2;
        unsigned long *v = realloc(d->v, (size_t)cap * sizeof(*v));
        if (!v)
            return false;
        d->v = v;
        d->cap = cap;
    }
    d->v[d->n++] = (unsigned long)img->w;
    d->v[d->n++] = (unsigned long)img->h;
    for (int i = 0; i < img->w * img->h; i++) {
        uint32_t p = img->px[i];
        uint32_t a = p >> 24, out = 0;
        if (a) {
            out = a << 24;
            for (int s = 0; s <= 16; s += 8) {
                uint32_t c = ((p >> s & 0xff) * 255 + a / 2) / a;
                out |= (c > 255 ? 255 : c) << s;
            }
        }
        d->v[d->n++] = out;
    }
    return true;
}

/* From one source image: every icon size below its own, plus the
 * image itself when it is not larger than the largest of them. */
static void icon_from_one(IconData *d, const IconImg *src)
{
    int side = src->w > src->h ? src->w : src->h;
    for (int i = 0; i < NICON_SIZES && icon_sizes[i] < side; i++) {
        IconImg s = scale_to_side(src, icon_sizes[i]);
        icon_add(d, &s);
        free(s.px);
    }
    if (side <= icon_sizes[NICON_SIZES - 1])
        icon_add(d, src);
}

/* ------------------------------------------------------- theme lookup */

/* The icon base directories in lookup order: $HOME/.icons,
 * $XDG_DATA_HOME/icons (default ~/.local/share/icons), then
 * <dir>/icons for each $XDG_DATA_DIRS entry (default /usr/local/share
 * and /usr/share).  `sub` replaces "icons" for the data dirs, so the
 * same walk finds <dir>/pixmaps.  Calls `found` until it returns
 * true. */
static bool each_base(const char *sub, bool with_home,
                      bool (*found)(const char *base, void *ctx),
                      void *ctx)
{
    char path[4096];
    const char *home = getenv("HOME");
    if (with_home && home && home[0] == '/') {
        snprintf(path, sizeof(path), "%s/.icons", home);
        if (found(path, ctx))
            return true;
    }
    const char *dh = getenv("XDG_DATA_HOME");
    if (with_home && dh && dh[0] == '/') {
        snprintf(path, sizeof(path), "%s/%s", dh, sub);
        if (found(path, ctx))
            return true;
    } else if (with_home && home && home[0] == '/') {
        snprintf(path, sizeof(path), "%s/.local/share/%s", home, sub);
        if (found(path, ctx))
            return true;
    }
    const char *dirs = getenv("XDG_DATA_DIRS");
    if (!dirs || !dirs[0])
        dirs = "/usr/local/share:/usr/share";
    while (*dirs) {
        size_t len = strcspn(dirs, ":");
        if (dirs[0] == '/') { /* relative entries are invalid */
            snprintf(path, sizeof(path), "%.*s/%s", (int)len, dirs, sub);
            if (found(path, ctx))
                return true;
        }
        dirs += len + (dirs[len] == ':');
    }
    return false;
}

typedef struct ThemeHit {
    const char *name;
    char hicolor[4200];       /* the hicolor dir holding the icon */
    bool have[NTHEME_SIZES];  /* which fixed sizes it has */
} ThemeHit;

static void theme_path(const ThemeHit *t, int size, char *out, size_t n)
{
    snprintf(out, n, "%s/%dx%d/apps/%s.png", t->hicolor, size, size,
             t->name);
}

/* the first base whose hicolor theme has the icon in any size */
static bool theme_probe(const char *base, void *ctx)
{
    ThemeHit *t = ctx;
    snprintf(t->hicolor, sizeof(t->hicolor), "%s/hicolor", base);
    bool any = false;
    for (int i = 0; i < NTHEME_SIZES; i++) {
        char path[4400];
        theme_path(t, theme_sizes[i], path, sizeof(path));
        t->have[i] = is_file(path);
        any |= t->have[i];
    }
    return any;
}

/* Each icon size from the theme's own image of that size, else
 * scaled down from the smallest larger one it has. */
static void icon_from_theme(IconData *d, const ThemeHit *t)
{
    IconImg cache[NTHEME_SIZES] = {0};
    bool tried[NTHEME_SIZES] = {0};
    for (int i = 0; i < NICON_SIZES; i++) {
        int want = icon_sizes[i], src = -1;
        for (int j = 0; j < NTHEME_SIZES && src < 0; j++)
            if (t->have[j] && theme_sizes[j] >= want) {
                if (!tried[j]) {
                    char path[4400];
                    theme_path(t, theme_sizes[j], path, sizeof(path));
                    tried[j] = true;
                    if (!load_png(path, &cache[j]))
                        continue; /* unreadable: try a larger one */
                }
                if (cache[j].px)
                    src = j;
            }
        if (src < 0)
            continue; /* nothing this large: smaller sizes only */
        const IconImg *s = &cache[src];
        if (s->w == want && s->h == want) {
            icon_add(d, s);
        } else {
            IconImg scaled = scale_to_side(s, want);
            icon_add(d, &scaled);
            free(scaled.px);
        }
    }
    for (int j = 0; j < NTHEME_SIZES; j++)
        free(cache[j].px);
}

typedef struct PixmapHit {
    const char *name;
    char path[4400];
} PixmapHit;

static bool pixmap_probe(const char *base, void *ctx)
{
    PixmapHit *p = ctx;
    snprintf(p->path, sizeof(p->path), "%s/%s.png", base, p->name);
    return is_file(p->path);
}

/* ---------------------------------------------------------------- API */

void mtk_window_apply_icon(MtkWindow *win)
{
    MtkApp *app = win->app;
    if (win->popup)
        return;
    if (app->icon)
        XChangeProperty(app->dpy, win->xwin, app->net_wm_icon, XA_CARDINAL,
                        32, PropModeReplace, (unsigned char *)app->icon,
                        app->icon_len);
    else
        XDeleteProperty(app->dpy, win->xwin, app->net_wm_icon);
}

bool mtk_app_set_icon(MtkApp *app, const char *name)
{
    IconData d = {0};
    if (!name) {
        /* no icon: remove it from every window */
    } else if (strchr(name, '/')) {
        IconImg img;
        if (!load_png(name, &img))
            return false;
        icon_from_one(&d, &img);
        free(img.px);
    } else if (name[0]) {
        ThemeHit t = {.name = name};
        PixmapHit p = {.name = name};
        IconImg img;
        if (each_base("icons", true, theme_probe, &t)) {
            icon_from_theme(&d, &t);
        } else if (each_base("pixmaps", false, pixmap_probe, &p) &&
                   load_png(p.path, &img)) {
            icon_from_one(&d, &img);
            free(img.px);
        }
    }
    if (name && d.n == 0) { /* not found or unreadable: keep the old */
        free(d.v);
        return false;
    }
    free(app->icon);
    app->icon = d.v;
    app->icon_len = d.n;
    for (MtkWindow *w = app->windows; w; w = w->next)
        mtk_window_apply_icon(w);
    return true;
}
