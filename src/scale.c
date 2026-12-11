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
 * Scale: a value slider in the XmScale look — a sunken trough and a
 * raised thumb with a centre notch.  Clicking the trough jumps the
 * thumb under the pointer and keeps dragging it, the way media
 * seek bars behave.
 */

#include <stdlib.h>

#include "internal.h"

enum { FOCUS = 1, THUMB_MIN = 8 };

static bool sc_enabled(const MtkScale *s)
{
    return s->maxval > s->minval;
}

/* Trough rectangle (inside the focus margin). */
static void sc_trough(const MtkScale *s, int *x, int *y, int *w, int *h)
{
    const MtkWidget *b = &s->base;
    *x = b->x + FOCUS;
    *y = b->y + FOCUS;
    *w = b->w - 2 * FOCUS;
    *h = b->h - 2 * FOCUS;
}

/* Length of the thumb along the travel axis. */
static int sc_thumb_len(const MtkScale *s)
{
    int tx, ty, tw, th;
    sc_trough(s, &tx, &ty, &tw, &th);
    int span = (s->horizontal ? tw : th) - 2 * MTK_BEVEL;
    int len = MTK_SCALE_THUMB;
    if (len > span / 2)
        len = span / 2;
    return len < THUMB_MIN ? THUMB_MIN : len;
}

/* Free travel of the thumb in pixels. */
static int sc_travel(const MtkScale *s)
{
    int tx, ty, tw, th;
    sc_trough(s, &tx, &ty, &tw, &th);
    int t = (s->horizontal ? tw : th) - 2 * MTK_BEVEL - sc_thumb_len(s);
    return t > 0 ? t : 0;
}

/* Thumb offset from the start of the travel (left, or top). */
static int sc_thumb_pos(const MtkScale *s)
{
    if (!sc_enabled(s))
        return 0;
    long range = (long)s->maxval - s->minval;
    long off = (long)sc_travel(s) * (s->value - s->minval) / range;
    /* vertical scales keep the maximum at the top, as Motif did */
    return s->horizontal ? (int)off : sc_travel(s) - (int)off;
}

static int sc_clamp(const MtkScale *s, int v)
{
    if (v < s->minval)
        return s->minval;
    if (v > s->maxval)
        return s->maxval;
    return v;
}

/* Value for a thumb offset along the travel. */
static int sc_value_at(const MtkScale *s, int pos)
{
    int travel = sc_travel(s);
    if (travel <= 0)
        return s->minval;
    if (pos < 0)
        pos = 0;
    if (pos > travel)
        pos = travel;
    if (!s->horizontal)
        pos = travel - pos;
    long range = (long)s->maxval - s->minval;
    /* round to the nearest value so the thumb follows the pointer */
    return s->minval + (int)(((long)pos * range + travel / 2) / travel);
}

/* A user change: clamp, store, notify. */
static void sc_user_set(MtkScale *s, int v)
{
    v = sc_clamp(s, v);
    if (v == s->value)
        return;
    s->value = v;
    mtk_window_damage(s->base.win);
    if (s->on_change)
        s->on_change(s, s->data);
}

static void sc_draw(MtkWidget *w)
{
    MtkScale *s = (MtkScale *)w;
    MtkWindow *win = w->win;
    MtkPalette *p = &win->app->pal;

    if (win->focus == w)
        mtk_draw_rect(win, w->x, w->y, w->w, w->h, p->highlight);

    int tx, ty, tw, th;
    sc_trough(s, &tx, &ty, &tw, &th);
    if (tw <= 2 * MTK_BEVEL || th <= 2 * MTK_BEVEL)
        return;
    mtk_fill_rect(win, tx, ty, tw, th, p->select);
    mtk_draw_bevel(win, tx, ty, tw, th, MTK_BEVEL, true);
    if (!sc_enabled(s))
        return;

    int len = sc_thumb_len(s);
    int pos = sc_thumb_pos(s);
    int ix = tx + MTK_BEVEL, iy = ty + MTK_BEVEL;
    int iw = tw - 2 * MTK_BEVEL, ih = th - 2 * MTK_BEVEL;

    if (s->horizontal) {
        if (s->fill && pos > 0)
            mtk_fill_rect(win, ix, iy, pos + len / 2, ih, p->primary);
        int x = ix + pos;
        mtk_fill_rect(win, x, iy, len, ih, s->dragging ? p->active : p->bg);
        mtk_draw_bevel(win, x, iy, len, ih, MTK_BEVEL, false);
        if (ih > 2 * MTK_BEVEL + 2) { /* the centre notch */
            int cx = x + len / 2 - 1;
            mtk_fill_rect(win, cx, iy + MTK_BEVEL, 1, ih - 2 * MTK_BEVEL,
                          p->bottom_shadow);
            mtk_fill_rect(win, cx + 1, iy + MTK_BEVEL, 1,
                          ih - 2 * MTK_BEVEL, p->top_shadow);
        }
    } else {
        if (s->fill && pos + len / 2 < ih)
            mtk_fill_rect(win, ix, iy + pos + len / 2, iw,
                          ih - pos - len / 2, p->primary);
        int y = iy + pos;
        mtk_fill_rect(win, ix, y, iw, len, s->dragging ? p->active : p->bg);
        mtk_draw_bevel(win, ix, y, iw, len, MTK_BEVEL, false);
        if (iw > 2 * MTK_BEVEL + 2) {
            int cy = y + len / 2 - 1;
            mtk_fill_rect(win, ix + MTK_BEVEL, cy, iw - 2 * MTK_BEVEL, 1,
                          p->bottom_shadow);
            mtk_fill_rect(win, ix + MTK_BEVEL, cy + 1, iw - 2 * MTK_BEVEL,
                          1, p->top_shadow);
        }
    }
}

/* Pointer coordinate along the travel axis, relative to the start of
 * the travel. */
static int sc_coord(const MtkScale *s, int x, int y)
{
    int tx, ty, tw, th;
    sc_trough(s, &tx, &ty, &tw, &th);
    return s->horizontal ? x - tx - MTK_BEVEL : y - ty - MTK_BEVEL;
}

static bool sc_event(MtkWidget *w, XEvent *ev)
{
    MtkScale *s = (MtkScale *)w;
    if (!sc_enabled(s))
        return ev->type == ButtonPress && ev->xbutton.button <= 3;

    switch (ev->type) {
    case ButtonPress: {
        unsigned b = ev->xbutton.button;
        int step = s->step > 0 ? s->step : 1;
        if (b == Button4 || b == 6) { /* wheel up / left: increase */
            sc_user_set(s, s->value + step);
            return true;
        }
        if (b == Button5 || b == 7) {
            sc_user_set(s, s->value - step);
            return true;
        }
        if (b != Button1 && b != Button2)
            return false;
        int c = sc_coord(s, ev->xbutton.x, ev->xbutton.y);
        int pos = sc_thumb_pos(s), len = sc_thumb_len(s);
        if (c >= pos && c < pos + len) {
            s->drag_off = c - pos;     /* grabbed the thumb itself */
        } else {
            s->drag_off = len / 2;     /* jump: centre on the pointer */
            sc_user_set(s, sc_value_at(s, c - s->drag_off));
        }
        s->dragging = true;
        mtk_window_damage(w->win);
        return true;
    }
    case MotionNotify:
        if (s->dragging)
            sc_user_set(s, sc_value_at(s, sc_coord(s, ev->xmotion.x,
                                                   ev->xmotion.y) -
                                              s->drag_off));
        return true;
    case ButtonRelease:
        if (ev->xbutton.button != Button1 && ev->xbutton.button != Button2)
            return false;
        if (s->dragging) {
            s->dragging = false;
            mtk_window_damage(w->win);
            if (s->on_release)
                s->on_release(s, s->data);
        }
        return true;
    }
    return false;
}

static bool sc_key(MtkWidget *w, XKeyEvent *ev, KeySym sym, const char *text)
{
    (void)text;
    MtkScale *s = (MtkScale *)w;
    if (!sc_enabled(s) || (ev->state & Mod1Mask))
        return false;
    int step = s->step > 0 ? s->step : 1;
    int page = s->page > 0 ? s->page : step * 10;
    KeySym inc = s->horizontal ? XK_Right : XK_Up;
    KeySym dec = s->horizontal ? XK_Left : XK_Down;
    if (sym == inc)
        sc_user_set(s, s->value + step);
    else if (sym == dec)
        sc_user_set(s, s->value - step);
    else if (sym == XK_Page_Up)
        sc_user_set(s, s->value + page);
    else if (sym == XK_Page_Down)
        sc_user_set(s, s->value - page);
    else if (sym == XK_Home)
        sc_user_set(s, s->minval);
    else if (sym == XK_End)
        sc_user_set(s, s->maxval);
    else
        return false;
    if (s->on_release) /* a key step is a complete change */
        s->on_release(s, s->data);
    return true;
}

static void sc_destroy(MtkWidget *w)
{
    free(w);
}

static void sc_measure(MtkWidget *w, int *nw, int *nh)
{
    MtkScale *s = (MtkScale *)w;
    *nw = s->horizontal ? -1 : MTK_SCALE_W;
    *nh = s->horizontal ? MTK_SCALE_W : -1;
}

static const MtkWidgetOps sc_ops = {
    .draw = sc_draw,
    .event = sc_event,
    .key = sc_key,
    .destroy = sc_destroy,
    .measure = sc_measure,
};

MtkScale *mtk_scale_create(MtkWindow *win, MtkWidget *parent,
                           bool horizontal, int minval, int maxval,
                           int value)
{
    MtkScale *s = calloc(1, sizeof(*s));
    mtk_widget_init(&s->base, win, parent, &sc_ops);
    s->base.can_focus = true;
    s->horizontal = horizontal;
    s->minval = minval;
    s->maxval = maxval > minval ? maxval : minval;
    s->step = 1;
    s->value = sc_clamp(s, value);
    return s;
}

void mtk_scale_set_range(MtkScale *s, int minval, int maxval)
{
    s->minval = minval;
    s->maxval = maxval > minval ? maxval : minval;
    s->value = sc_clamp(s, s->value);
    if (!sc_enabled(s))
        s->dragging = false;
    mtk_window_damage(s->base.win);
}

void mtk_scale_set_value(MtkScale *s, int value)
{
    if (s->dragging)
        return; /* the user's hand wins */
    value = sc_clamp(s, value);
    if (value != s->value) {
        s->value = value;
        mtk_window_damage(s->base.win);
    }
}
