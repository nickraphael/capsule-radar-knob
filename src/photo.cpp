#include "photo.h"
#include "config.h"          // the board header may override PH_MAXW / PH_MAXH (round panels)
#include <mutex>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#if defined(ESP_PLATFORM)
#include <esp_heap_caps.h>
#endif

// Largest photo shown, in px. The image proxy resizes to this and the UI places the photo from
// the real decoded size. A board header can override both: on a round panel the photo's top
// corners must stay inside the glass (see board_knob_18.h).
#ifndef PH_MAXW
#define PH_MAXW 232
#endif
#ifndef PH_MAXH
#define PH_MAXH 156
#endif

static std::mutex  s_m;
static lv_color_t *s_buf = nullptr;
static char s_want[10] = "", s_doneHex[10] = "", s_credit[40] = "";
static int  s_w = 0, s_h = 0;
static int  s_fw = 0, s_fh = 0;                  // the large copy (PHOTO_FULLSCREEN); 0 = none
static bool s_ready = false;
static unsigned s_seq = 0;                       // bumped on every commit, so the UI can redraw at once

static lv_color_t *ensure_buf() {
    if (!s_buf) {
        const size_t sz = (size_t)PH_MAXW * PH_MAXH * sizeof(lv_color_t);
#if defined(ESP_PLATFORM)
        s_buf = (lv_color_t *)heap_caps_malloc(sz, MALLOC_CAP_SPIRAM);
#else
        s_buf = (lv_color_t *)malloc(sz);
#endif
    }
    return s_buf;
}

void photo_request(const char *hex) {
    std::lock_guard<std::mutex> g(s_m);
    snprintf(s_want, sizeof(s_want), "%s", hex ? hex : "");
}

bool photo_pending(char *o, size_t n) {
    std::lock_guard<std::mutex> g(s_m);
    if (s_want[0] && strcmp(s_want, s_doneHex) != 0) { snprintf(o, n, "%s", s_want); return true; }
    return false;
}

lv_color_t *photo_buffer(int *mw, int *mh) {
    if (mw) *mw = PH_MAXW;
    if (mh) *mh = PH_MAXH;
    return ensure_buf();
}

void photo_commit(int w, int h, const char *hex, const char *credit) {
    photo_commit_full(w, h, 0, 0, hex, credit);
}

void photo_commit_full(int w, int h, int fw, int fh, const char *hex, const char *credit) {
    std::lock_guard<std::mutex> g(s_m);
    snprintf(s_doneHex, sizeof(s_doneHex), "%s", hex ? hex : "");
    snprintf(s_credit,  sizeof(s_credit),  "%s", credit ? credit : "");
    s_w = w; s_h = h;
    s_ready = (w > 0 && h > 0);
    s_fw = s_ready ? fw : 0; s_fh = s_ready ? fh : 0;
    s_seq++;
}

unsigned photo_seq(void) {
    std::lock_guard<std::mutex> g(s_m);
    return s_seq;
}

#if defined(PHOTO_FULLSCREEN)
static lv_color_t *s_fullBuf = nullptr;
lv_color_t *photo_full_buffer(int *mw, int *mh) {
    if (mw) *mw = PH_FULL_W;
    if (mh) *mh = PH_FULL_H;
    if (!s_fullBuf) {
        const size_t sz = (size_t)PH_FULL_W * PH_FULL_H * sizeof(lv_color_t);
#if defined(ESP_PLATFORM)
        s_fullBuf = (lv_color_t *)heap_caps_malloc(sz, MALLOC_CAP_SPIRAM);
#else
        s_fullBuf = (lv_color_t *)malloc(sz);
#endif
    }
    return s_fullBuf;
}
#else
lv_color_t *photo_full_buffer(int *mw, int *mh) { if (mw) *mw = 0; if (mh) *mh = 0; return nullptr; }
#endif

bool photo_get_full(const char *hex, int *w, int *h) {
    std::lock_guard<std::mutex> g(s_m);
    if (!(hex && s_ready && s_fw > 0 && s_fh > 0 && strcmp(hex, s_doneHex) == 0)) return false;
    if (w) *w = s_fw;
    if (h) *h = s_fh;
    return true;
}

bool photo_get(const char *hex, int *w, int *h, char *credit, size_t cn) {
    std::lock_guard<std::mutex> g(s_m);
    if (hex && s_ready && s_doneHex[0] && strcmp(hex, s_doneHex) == 0) {
        if (w) *w = s_w;
        if (h) *h = s_h;
        if (credit) snprintf(credit, cn, "%s", s_credit);
        return true;
    }
    return false;
}

bool photo_done(const char *hex) {
    std::lock_guard<std::mutex> g(s_m);
    return hex && s_doneHex[0] && strcmp(hex, s_doneHex) == 0;   // committed (photo or not)
}
