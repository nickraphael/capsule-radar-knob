// M3 UI: tileview (radar / list / stats) + tap-to-inspect detail card.
// Pure LVGL, portable. Taps hit-test via radar::hitTest; selection lives in radar.
#include "ui.h"
#include "radar_view.h"
#include "route.h"
#include "photo.h"
#include "weather.h"
#include "wx_radar.h"
#include "cloud_image.h"
#include "airports.h"
#include "config.h"
#include <lvgl.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <math.h>
#if defined(ESP_PLATFORM)
#include <esp_heap_caps.h>        // PSRAM allocation for the pre-scaled weather picture
#endif
#include <vector>
#if defined(SWIPE_SLIDE)
#include "display.h"              // page slide: offscreen render of the next page, then slide (fork-only)
#endif
#if defined(AIRPORT_SELECT)
#include "airports.h"             // the airport info card and list rows (fork-only)
#include <time.h>
#endif

// The weather radar / cloud picture is WX_RADAR_SIZE px across, shown 1:1 (it is a crop of a larger
// source image, so a smaller canvas would show LESS area, not the same area smaller). On a round glass of
// about that size it fills the whole screen edge to edge and looks zoomed in, where the 466 px boards
// leave ~53 px of margin around it. WX_VIEW_D is the diameter it is SHOWN at: when it is smaller than
// WX_RADAR_SIZE the picture is scaled down once, into its own buffer, whenever a new one arrives
// (wx_prescale), with its rings and labels scaled to match, so it shows the same area, just smaller.
// Default: unscaled. This sits up here, ahead of every use: an undefined macro in "#if WX_VIEW_D != ..."
// counts as 0, which would silently compile the scaling code on boards that never set it.
#ifndef WX_VIEW_D
#define WX_VIEW_D WX_RADAR_SIZE
#endif

#define UI_GREEN lv_color_hex(0x1DFF86)
#define UI_INK   lv_color_hex(0xEAFFF3)
#define UI_SOFT  lv_color_hex(0x9AFFC8)
#define UI_DIM   lv_color_hex(0x5F7A6C)
#define UI_PANEL lv_color_hex(0x0C160F)
#define UI_EMERG lv_color_hex(0xFF5A3C)

static lv_obj_t *s_tv = nullptr;
static lv_obj_t *s_tileRadar = nullptr, *s_tileList = nullptr, *s_tileStats = nullptr, *s_tileWeather = nullptr;
static lv_obj_t *s_card = nullptr, *s_cardTitle = nullptr, *s_cardL = nullptr, *s_cardR = nullptr;
static lv_obj_t *s_cardRoute = nullptr;
static lv_obj_t *s_photo = nullptr, *s_photoCredit = nullptr;   // aircraft photo above the card
#if defined(PHOTO_FULLSCREEN)
static char s_pfHex[10] = "";            // the aircraft whose photo is showing full screen ("" = none; see ui_photo_full_*)
#endif
static char s_lastRouteReq[12] = "";
static lv_obj_t *s_hudWifi = nullptr, *s_hudCount = nullptr, *s_hudClock = nullptr, *s_hudBatt = nullptr, *s_hudDate = nullptr;
static lv_obj_t *s_hudBars[4] = { nullptr, nullptr, nullptr, nullptr };   // WiFi signal-strength bars
static lv_obj_t *s_list = nullptr;
static lv_obj_t *s_listEmptyLbl = nullptr;   // "No aircraft or airports in range": shown by build_list() when the list has no rows
static lv_obj_t *s_statsLbl = nullptr;
static lv_obj_t *s_statsNet = nullptr;
static lv_obj_t *s_hudGps   = nullptr;   // HUD satellite icon (hidden unless GPS auto-location is on)
static lv_obj_t *s_statsGps = nullptr;   // Stats view GPS status line
static lv_obj_t *s_weatherNow = nullptr, *s_weatherMeta = nullptr, *s_weatherDays = nullptr;
static lv_obj_t *s_wxCanvas = nullptr, *s_wxStatus = nullptr, *s_wxAirport = nullptr;
static lv_obj_t *s_wxFooter = nullptr, *s_wxMeta = nullptr, *s_wxAttrib = nullptr;
static lv_obj_t *s_wxRings[3] = { nullptr, nullptr, nullptr };
static lv_obj_t *s_wxNorth = nullptr, *s_wxCenter = nullptr, *s_wxRange = nullptr;
static lv_obj_t *s_weatherModeBtn = nullptr, *s_weatherModeLbl = nullptr;
static lv_obj_t *s_weatherTitle = nullptr;
enum WeatherViewMode { WEATHER_RADAR, WEATHER_CLOUDS, WEATHER_FORECAST };
#if defined(WEATHER_DEFAULT_FORECAST)
static WeatherViewMode s_weatherMode = WEATHER_FORECAST;   // this board opens the weather page on the 3-day forecast
#else
static WeatherViewMode s_weatherMode = WEATHER_RADAR;
#endif
// The point the weather is for (the home position), set by main; shown on the weather page.
static double s_geoLat = 0, s_geoLon = 0;
static bool   s_geoValid = false;
static lv_obj_t *s_wxLoc = nullptr;      // location line on the weather page (boards that define WEATHER_LOC_Y)
static lv_obj_t *s_fcCurrent = nullptr, *s_fcCondition = nullptr, *s_fcUpdated = nullptr;
static lv_obj_t *s_fcMetricName[3] = { nullptr, nullptr, nullptr };
static lv_obj_t *s_fcMetricValue[3] = { nullptr, nullptr, nullptr };
static lv_obj_t *s_fcDay[3] = { nullptr, nullptr, nullptr };
static lv_obj_t *s_fcDayCondition[3] = { nullptr, nullptr, nullptr };
static lv_obj_t *s_fcDayTemp[3] = { nullptr, nullptr, nullptr };
static lv_obj_t *s_fcDayRain[3] = { nullptr, nullptr, nullptr };

// --------------------------------------------------------------------- units
// 0 = Aviation (ft, kt, km) · 1 = Metric (m, km/h, km) · 2 = Imperial (ft, mph, mi).
// The feed gives altitude in ft, speed in kt, vertical speed in fpm, distance in km.
static int s_units = 0;
void ui_set_units(int u) {
    s_units = (u < 0 || u > 2) ? 0 : u;
    radar::setUnits(s_units);   // scope altitude labels (ft/m) follow the same preset
}

// Accessibility: "large text" swaps every font one-or-two steps up. The flag must be
// set BEFORE ui_create() — fonts are baked into the widgets at creation time (the web
// toggle saves to NVS and reboots, so it always takes effect through this path).
static bool s_bigText = false;
void ui_set_large_text(bool on) { s_bigText = on; }
static const lv_font_t *F12() { return s_bigText ? &lv_font_montserrat_16 : &lv_font_montserrat_12; }
static const lv_font_t *F14() { return s_bigText ? &lv_font_montserrat_18 : &lv_font_montserrat_14; }
static const lv_font_t *F16() { return s_bigText ? &lv_font_montserrat_20 : &lv_font_montserrat_16; }

static void fmt_alt(char *b, size_t n, float ft, bool gnd) {
    if (gnd)            snprintf(b, n, "GND");
    else if (s_units == 1) snprintf(b, n, "%.0f m",  ft * 0.3048f);
    else                snprintf(b, n, "%.0f ft", ft);
}
static void fmt_spd(char *b, size_t n, float kt) {
    if (kt != kt)          snprintf(b, n, "-");
    else if (s_units == 1) snprintf(b, n, "%.0f km/h", kt * 1.852f);
    else if (s_units == 2) snprintf(b, n, "%.0f mph",  kt * 1.15078f);
    else                   snprintf(b, n, "%.0f kt",   kt);
}
static void fmt_vs(char *b, size_t n, float fpm) {
    if (fpm != fpm)        snprintf(b, n, "-");
    else if (s_units == 1) snprintf(b, n, "%+.1f m/s", fpm * 0.00508f);
    else                   snprintf(b, n, "%+.0f fpm", fpm);
}
static float dist_val(float km) {
    if (s_units == 0) return km * 0.539957f;   // Aviation -> nautical miles
    if (s_units == 2) return km * 0.621371f;   // Imperial -> miles
    return km;                                   // Metric   -> km
}
static const char *dist_unit(void) { return s_units == 0 ? "nm" : (s_units == 2 ? "mi" : "km"); }

static float weather_temp(float c) { return s_units == 2 ? c * 1.8f + 32.0f : c; }
// "\xC2\xB0" is the UTF-8 degree sign; LVGL's built-in Montserrat fonts carry it (U+00B0).
static const char *weather_temp_unit(void) { return s_units == 2 ? "\xC2\xB0" "F" : "\xC2\xB0" "C"; }
static float weather_wind(float kmh) {
    if (s_units == 0) return kmh * 0.539957f;
    if (s_units == 2) return kmh * 0.621371f;
    return kmh;
}
static const char *weather_wind_unit(void) { return s_units == 0 ? "kt" : (s_units == 2 ? "mph" : "km/h"); }
static const char *cardinal(float deg) {
    static const char *p[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    int i = ((int)(deg + 22.5f) / 45) & 7;
    return p[i];
}

// Fold Latin-1 accents / drop any other non-ASCII so the Montserrat font never hits a
// missing glyph (which renders as an empty box). Belt-and-suspenders for card text.
static void fold_ascii(char *s) {
    char *o = s;
    for (unsigned char *p = (unsigned char *)s; *p; ) {
        if (*p < 0x80) { *o++ = (char)*p++; continue; }
        if (*p == 0xC3 && p[1]) {                       // Latin-1 Supplement (U+00C0..U+00FF)
            const unsigned char d = p[1];
            char r;
            if      (d >= 0x80 && d <= 0x85) r = 'A';
            else if (d >= 0xA0 && d <= 0xA5) r = 'a';
            else if (d == 0x87)              r = 'C';
            else if (d == 0xA7)              r = 'c';
            else if (d >= 0x88 && d <= 0x8B) r = 'E';
            else if (d >= 0xA8 && d <= 0xAB) r = 'e';
            else if (d >= 0x8C && d <= 0x8F) r = 'I';
            else if (d >= 0xAC && d <= 0xAF) r = 'i';
            else if (d == 0x91)              r = 'N';
            else if (d == 0xB1)              r = 'n';
            else if (d >= 0x92 && d <= 0x96) r = 'O';
            else if (d >= 0xB2 && d <= 0xB6) r = 'o';
            else if (d >= 0x99 && d <= 0x9C) r = 'U';
            else if (d >= 0xB9 && d <= 0xBC) r = 'u';
            else                             r = '?';
            *o++ = r; p += 2; continue;
        }
        ++p;                                            // skip other multibyte lead + continuation
        while (*p >= 0x80 && *p < 0xC0) ++p;
    }
    *o = 0;
}

// ----------------------------------------------------------------- detail card
// Idle clock up (radar_view scene step >= 1): the HUD, zoom button and card make way for it.
static bool s_clockUp = false;

// Knob selection debounce (fork-only). While the ring is turning the detail card stays hidden, and
// its route/photo lookups are not started for every plane the ring passes; the card appears once
// the ring has been still for KNOB_CARD_DELAY_MS. refresh_card() honours s_cardHold, so the
// periodic data poll cannot show the card early. A tap or a list pick is deliberate: it cancels
// the hold and shows the card at once.
#ifndef KNOB_CARD_DELAY_MS
#define KNOB_CARD_DELAY_MS 500
#endif
static bool        s_cardHold = false;
static lv_timer_t *s_cardHoldTimer = nullptr;
#if defined(KNOB_LOOKUP_DELAY_MS)
static lv_timer_t *s_lookupTimer = nullptr;   // starts the route/photo lookups before the card shows
#endif
// Tapping the radar's background hides the card but keeps the selection (boards that define
// KEEP_SELECTION_ON_BG_TAP). This holds the hex of the aircraft whose card was dismissed: the card stays
// hidden only while that SAME aircraft stays selected, so any other selection (or none) ends it.
static char        s_dismissedHex[8] = {0};
static bool        s_listHold = false;     // the hold was set by the aircraft list (released when the radar tile returns)
static void card_hold_cancel(void) {
    s_cardHold = false;
    s_listHold = false;
    s_dismissedHex[0] = 0;                     // callers are deliberate selections: show the card
    if (s_cardHoldTimer) lv_timer_pause(s_cardHoldTimer);
}
// The aircraft list changed the selection. The radar's card sits on a tile nobody can see, and every
// poll refreshes it, so without this it would look up a route and photo for each aircraft the wheel
// passes. Held until the radar tile is on screen again.
static void card_hold_for_list(void) {
    s_listHold = true;
    s_cardHold = true;
    if (s_cardHoldTimer) lv_timer_pause(s_cardHoldTimer);
}

#if defined(AIRPORT_SELECT)
// The info card for a selected airport (fork-only): the aircraft card's own widgets, with airport facts in
// their places. Title: IATA and ICAO codes. Left: the airport's local time (daylight saving included, from
// its own time-zone rule, so it is right whatever zone the radar is in), distance, elevation. Right: bearing,
// the UTC offset, country. Bottom line: the name. No route or photo lookup happens for an airport.
static void airport_card(const AcInfo &in) {
    APInfo a;
    if (!airports_info_by_index(atoi(in.hex + 1), &a)) return;

    char timeS[8] = "--:--", zoneS[16] = "-";
    int hh = 0, mm = 0, offMin = 0;
    const time_t now = time(nullptr);
    if (now > 1700000000 && airports_local_time(a, (int64_t)now, &hh, &mm, &offMin)) {   // only once the clock has been set
        snprintf(timeS, sizeof(timeS), "%02d:%02d", hh, mm);
        const int ao = offMin < 0 ? -offMin : offMin;
        if (ao % 60) snprintf(zoneS, sizeof(zoneS), "UTC%c%d:%02d", offMin < 0 ? '-' : '+', ao / 60, ao % 60);
        else         snprintf(zoneS, sizeof(zoneS), "UTC%c%d", offMin < 0 ? '-' : '+', ao / 60);
    }

    char title[40];
    if (a.iata[0] && a.icao[0]) snprintf(title, sizeof(title), "%s  %s", a.iata, a.icao);
    else                        snprintf(title, sizeof(title), "%s", a.iata[0] ? a.iata : (a.icao[0] ? a.icao : "-"));
    fold_ascii(title);
    lv_label_set_text(s_cardTitle, title);
    lv_obj_set_style_text_color(s_cardTitle, lv_color_hex(AIRPORT_MARK_HEX), 0);

    char elevS[20] = "-";
    if (a.elevFt != -9999) fmt_alt(elevS, sizeof(elevS), (float)a.elevFt, false);
    char left[96], right[96];
    snprintf(left,  sizeof(left),  "TIME %s\nDIST %.1f %s\nELEV %s", timeS, dist_val(in.distKm), dist_unit(), elevS);
    snprintf(right, sizeof(right), "BRG  %03.0f\nZONE %s\nCTRY %s", in.bearingDeg, zoneS, a.cc[0] ? a.cc : "-");
    lv_label_set_text(s_cardL, left);
    lv_label_set_text(s_cardR, right);

    char nameS[64];
    snprintf(nameS, sizeof(nameS), "%s", a.name[0] ? a.name : a.place);
    fold_ascii(nameS);
    lv_label_set_text(s_cardRoute, nameS);

    s_lastRouteReq[0] = 0;                                  // nothing to look up for an airport
    if (s_photo)       lv_obj_add_flag(s_photo, LV_OBJ_FLAG_HIDDEN);
    if (s_photoCredit) lv_obj_add_flag(s_photoCredit, LV_OBJ_FLAG_HIDDEN);
}
#endif

static void refresh_card(void) {
    AcInfo in;
    const bool sel = radar::selected(in);
#if defined(KEEP_SELECTION_ON_BG_TAP)
    // A dismissed card stays hidden only while that same aircraft stays selected. Selecting another
    // aircraft, or none (the knob's "none" stop, or the aircraft leaving the feed), ends the dismissal.
    if (!sel || (s_dismissedHex[0] && strcmp(s_dismissedHex, in.hex) != 0)) s_dismissedHex[0] = 0;
#endif
#if defined(PHOTO_FULLSCREEN)
    if (s_pfHex[0] && (!sel || strcmp(s_pfHex, in.hex) != 0)) ui_photo_full_close();   // another aircraft, or none
#endif
    if (s_clockUp || s_cardHold || s_dismissedHex[0] || !sel) {
        lv_obj_add_flag(s_card, LV_OBJ_FLAG_HIDDEN);
        if (s_photo)       lv_obj_add_flag(s_photo, LV_OBJ_FLAG_HIDDEN);
        if (s_photoCredit) lv_obj_add_flag(s_photoCredit, LV_OBJ_FLAG_HIDDEN);
        if (!sel) s_lastRouteReq[0] = 0;
        return;
    }
    lv_obj_clear_flag(s_card, LV_OBJ_FLAG_HIDDEN);
#if defined(AIRPORT_SELECT)
    if (in.kind == AC_KIND_AIRPORT) { airport_card(in); return; }   // an airport: its own content, no route or photo
#endif

    char title[40];
    if (in.type[0]) snprintf(title, sizeof(title), "%s  %s", in.call[0] ? in.call : "-", in.type);
    else            snprintf(title, sizeof(title), "%s", in.call[0] ? in.call : "-");
    fold_ascii(title);
    lv_label_set_text(s_cardTitle, title);
    lv_obj_set_style_text_color(s_cardTitle, in.emergency ? UI_EMERG : UI_INK, 0);

    char altS[16], vsS[24], spdS[16], sqS[16], hdgS[8];
    fmt_alt(altS, sizeof(altS), in.altFt, in.onGround);
    fmt_vs (vsS,  sizeof(vsS),  in.vsFpm);
    fmt_spd(spdS, sizeof(spdS), in.gsKt);
    if (in.squawk < 0)          snprintf(sqS, sizeof(sqS), "-");
    else                        snprintf(sqS, sizeof(sqS), "%04d", in.squawk);
    // HDG is the aircraft's own ground track (what rotates the glyph), not the bearing
    // from home — NaN (unknown) prints as "-".
    if (in.track != in.track)   snprintf(hdgS, sizeof(hdgS), "-");
    else                        snprintf(hdgS, sizeof(hdgS), "%03.0f", in.track);

    char left[96], right[96];
    snprintf(left,  sizeof(left),  "ALT  %s\nSPD  %s\nDIST %.1f %s", altS, spdS, dist_val(in.distKm), dist_unit());
    snprintf(right, sizeof(right), "V/S  %s\nHDG  %s\nSQK  %s", vsS, hdgS, sqS);
    lv_label_set_text(s_cardL, left);
    lv_label_set_text(s_cardR, right);

    // route (origin -> destination), looked up asynchronously by callsign
    if (in.call[0] && strcmp(in.call, s_lastRouteReq) != 0) {
        snprintf(s_lastRouteReq, sizeof(s_lastRouteReq), "%s", in.call);
        route_request(in.call);
    }
    char rfrom[40], rto[40];
    if (!in.call[0]) {
        lv_label_set_text(s_cardRoute, "Route -");                 // no callsign -> nothing to look up
    } else if (route_get(in.call, rfrom, sizeof(rfrom), rto, sizeof(rto))) {
        char rt[96];
        if (rfrom[0] || rto[0]) snprintf(rt, sizeof(rt), "%s -> %s", rfrom[0] ? rfrom : "?", rto[0] ? rto : "?");
        else                    snprintf(rt, sizeof(rt), "Route unavailable");
        fold_ascii(rt);
        lv_label_set_text(s_cardRoute, rt);
    } else {
        lv_label_set_text(s_cardRoute, "Looking up route...");     // pending: lookup in flight
    }

    // aircraft photo (planespotters), shown above the card when one is available
    if (in.hex[0]) photo_request(in.hex);
    int pw = 0, ph = 0; char pcred[40];
    if (s_photo && in.hex[0] && photo_get(in.hex, &pw, &ph, pcred, sizeof(pcred)) && pw > 0 && ph > 0) {
        int mw, mh;
        lv_color_t *pbuf = photo_buffer(&mw, &mh);
        lv_canvas_set_buffer(s_photo, pbuf, pw, ph, LV_IMG_CF_TRUE_COLOR);
        lv_obj_set_size(s_photo, pw, ph);
        lv_obj_align(s_photo, LV_ALIGN_CENTER, 0, -28 - ph / 2);   // sit lower: fill the band down to the card
        lv_obj_clear_flag(s_photo, LV_OBJ_FLAG_HIDDEN);
        lv_obj_invalidate(s_photo);
        if (s_photoCredit) {
            char c[52];
            snprintf(c, sizeof(c), "Photo: %s", pcred[0] ? pcred : "planespotters.net");
            lv_label_set_text(s_photoCredit, c);
            lv_obj_align_to(s_photoCredit, s_photo, LV_ALIGN_OUT_BOTTOM_MID, 0, 1);
            lv_obj_clear_flag(s_photoCredit, LV_OBJ_FLAG_HIDDEN);
        }
    } else if (s_photo) {
        // No image to show yet: hide the canvas, but use the caption line to tell the
        // user what's happening — "Loading..." while the fetch is in flight, or a quiet
        // "No photo" once it finished without one. Unobtrusive (small, dim) but informative.
        lv_obj_add_flag(s_photo, LV_OBJ_FLAG_HIDDEN);
        if (s_photoCredit) {
            const bool done = in.hex[0] && photo_done(in.hex);
            lv_label_set_text(s_photoCredit, done ? "No photo available" : "Loading photo...");
            lv_obj_align(s_photoCredit, LV_ALIGN_CENTER, 0, -104);   // where the photo would sit
            lv_obj_clear_flag(s_photoCredit, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

// --------------------------------------------------------------------- input
static bool s_longPressed = false;
static int s_rangeIdx = -1;
static float s_rangeKm = RANGE_KM_DEFAULT;   // current display range (km), for the stats view
static void (*s_rangeCb)(float) = nullptr;
static lv_obj_t *s_zoomBtn = nullptr, *s_zoomLbl = nullptr;
static lv_obj_t *s_offBtn = nullptr, *s_offLbl = nullptr, *s_offRing = nullptr;
static void (*s_poweroffCb)(void) = nullptr;
static uint32_t s_offT0 = 0;
static bool s_offFired = false;
static lv_timer_t *s_offRestoreTimer = nullptr;

// The button exists only on boards that can actually power off: it stays hidden until a
// non-null callback is registered (null hides it again).
void ui_set_poweroff_cb(void (*cb)(void)) {
    s_poweroffCb = cb;
    if (!s_offBtn) return;
    if (cb) lv_obj_clear_flag(s_offBtn, LV_OBJ_FLAG_HIDDEN);
    else   lv_obj_add_flag(s_offBtn, LV_OBJ_FLAG_HIDDEN);
}

// Power off needs a 1.5 s HOLD so a swipe or stray tap can't turn the radar off.
#define POWEROFF_HOLD_MS 1500
// If the radar is still running a few seconds after "Powering off", the shutdown didn't
// happen (e.g. the PMIC refused): go back to the hold prompt so the user isn't stuck.
#define POWEROFF_RESTORE_MS 5000
static void poweroff_restore_cb(lv_timer_t *t) {
    s_offRestoreTimer = nullptr;
    lv_timer_del(t);
    s_offFired = false;
    if (s_offLbl) lv_label_set_text(s_offLbl, LV_SYMBOL_POWER " Hold to power off");
    if (s_offRing) lv_arc_set_end_angle(s_offRing, 0);
}

// Hold progress: the finger covers the button label, so a ring round the screen edge fills
// clockwise from 12 o'clock over the hold and unwinds if the finger lifts early.
#define POWEROFF_UNWIND_MS 400   // a full ring unwinds in this long (a partial one, pro rata)
// The ring is never hidden, just set to zero length: showing or hiding a full-screen object
// repaints the whole screen (~200 ms), while an angle change repaints only the changed part.
static void off_ring_set(int32_t deg) {
    if (!s_offRing) return;
    lv_arc_set_end_angle(s_offRing, (uint16_t)(deg <= 0 ? 0 : deg > 360 ? 360 : deg));
}
static void off_ring_anim_cb(void *var, int32_t v) { (void)var; off_ring_set(v); }
static int32_t off_ring_deg() {
    if (!s_offRing) return 0;
    return lv_arc_get_angle_end(s_offRing);
}
static void off_ring_unwind() {
    const int32_t deg = off_ring_deg();
    if (deg <= 0) return;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_offRing);
    lv_anim_set_exec_cb(&a, off_ring_anim_cb);
    lv_anim_set_values(&a, deg, 0);
    lv_anim_set_time(&a, (uint32_t)(POWEROFF_UNWIND_MS * deg / 360));
    lv_anim_start(&a);
}

static void poweroff_cb(lv_event_t *e) {
    const lv_event_code_t c = lv_event_get_code(e);
    if (!s_offLbl) return;
    if (c == LV_EVENT_PRESSED) {
        if (s_offRestoreTimer) { lv_timer_del(s_offRestoreTimer); s_offRestoreTimer = nullptr; }
        // Pressed again mid-unwind: carry on from where the ring is instead of from empty.
        const int32_t deg = off_ring_deg();
        lv_anim_del(s_offRing, off_ring_anim_cb);
        s_offT0 = lv_tick_get() - (uint32_t)(POWEROFF_HOLD_MS * deg / 360); s_offFired = false;
        lv_label_set_text(s_offLbl, "Keep holding...");
    } else if (c == LV_EVENT_PRESSING && !s_offFired) {
        const uint32_t held = lv_tick_elaps(s_offT0);
        off_ring_set((int32_t)(360 * held / POWEROFF_HOLD_MS));
        if (held >= POWEROFF_HOLD_MS) {
            s_offFired = true;
            lv_label_set_text(s_offLbl, "Powering off");
            if (s_poweroffCb) s_poweroffCb();
            s_offRestoreTimer = lv_timer_create(poweroff_restore_cb, POWEROFF_RESTORE_MS, nullptr);
            lv_timer_set_repeat_count(s_offRestoreTimer, 1);
        }
    } else if ((c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) && !s_offFired) {
        lv_label_set_text(s_offLbl, LV_SYMBOL_POWER " Hold to power off");
        off_ring_unwind();
    }
}

void ui_set_range_cb(void (*cb)(float)) { s_rangeCb = cb; }

#if defined(RANGE_ON_STATS)
// ---- the range selector on the Stats page (fork-only: boards that define RANGE_ON_STATS) ----
#if defined(SETTINGS_PAGE)
#define HAS_THEME_SELECTOR 1       // the Settings page also gets a Theme dropdown, built like this one (see make_theme_selector)
#endif
// A dropdown under the STATS title listing the RANGE_STEPS_KM distances, in the user's unit. It replaces the
// zoom button that used to sit on the radar page, which now shows the range as plain text.
static lv_obj_t *s_rangeDd = nullptr;        // the dropdown
static lv_obj_t *s_rangeCap = nullptr;       // the "Range" caption beside it
static char      s_rangeOpts[96] = "";       // the option text the dropdown was last given (it is only rebuilt when this changes)
static char      s_rangeShown[16] = "";      // what the closed dropdown shows when the range is not one of the steps; LVGL keeps the pointer
static int       s_rangeSel = -1;            // the step that IS the current range, or -1 (a web-page range such as 15 km is not a step)

// The options in the user's distance unit, the selection, and what the closed dropdown shows.
static void range_selector_refresh(void) {
    if (!s_rangeDd) return;
    const int n = (int)(sizeof(RANGE_STEPS_KM) / sizeof(RANGE_STEPS_KM[0]));
    char opts[sizeof(s_rangeOpts)];
    size_t len = 0;
    opts[0] = '\0';
    for (int i = 0; i < n && len + 12 < sizeof(opts); ++i)
        len += (size_t)snprintf(opts + len, sizeof(opts) - len, "%s%.0f %s", i ? "\n" : "", dist_val(RANGE_STEPS_KM[i]), dist_unit());
    if (strcmp(opts, s_rangeOpts) != 0) {                      // the unit changed: new text (this resets the selection)
        snprintf(s_rangeOpts, sizeof(s_rangeOpts), "%s", opts);
        lv_dropdown_set_options(s_rangeDd, s_rangeOpts);
    }
    if (s_rangeSel >= 0) {
        lv_dropdown_set_selected(s_rangeDd, (uint16_t)s_rangeSel);
        lv_dropdown_set_text(s_rangeDd, NULL);                 // show the selected option
    } else {                                                   // not one of the steps: show the real range anyway
        snprintf(s_rangeShown, sizeof(s_rangeShown), "%.0f %s", dist_val(s_rangeKm), dist_unit());
        lv_dropdown_set_text(s_rangeDd, s_rangeShown);
    }
}

// Close the list if it is open. It is not a child of the Stats page while open (LVGL moves it onto the screen), so
// it would otherwise stay up over another page.
static void range_dropdown_close(void) {
    if (s_rangeDd && lv_obj_has_state(s_rangeDd, LV_STATE_CHECKED)) lv_dropdown_close(s_rangeDd);
}

#if defined(HAS_THEME_SELECTOR)
static lv_obj_t *s_themeDd = nullptr;        // the Theme dropdown
static lv_obj_t *s_themeCap = nullptr;       // the "Theme" caption beside it
static_assert(THEME_COUNT == 4, "the Theme dropdown lists four names: update make_theme_selector when themes change");

static void theme_dropdown_close(void) {
    if (s_themeDd && lv_obj_has_state(s_themeDd, LV_STATE_CHECKED)) lv_dropdown_close(s_themeDd);
}

// Show the theme that is really active: the long-press and the config page change it too. Not while its list is
// open (this runs on every poll while the page is up, and setting the selection would jump the open list), and
// only when it differs.
static void theme_selector_refresh(void) {
    if (!s_themeDd || lv_obj_has_state(s_themeDd, LV_STATE_CHECKED)) return;
    const uint16_t cur = (uint16_t)radar::theme();
    if (lv_dropdown_get_selected(s_themeDd) != cur) lv_dropdown_set_selected(s_themeDd, cur);
}
#endif

// Close every open dropdown list on the Settings page. A list is not a child of the page while open (LVGL moves it
// onto the screen), so it would otherwise stay up over another page.
static void settings_lists_close(void) {
    range_dropdown_close();
#if defined(HAS_THEME_SELECTOR)
    theme_dropdown_close();
#endif
}

// A range was picked from the list.
static void range_changed_cb(lv_event_t *e) {
    const int idx = (int)lv_dropdown_get_selected(lv_event_get_target(e));
    const int n = (int)(sizeof(RANGE_STEPS_KM) / sizeof(RANGE_STEPS_KM[0]));
    if (idx < 0 || idx >= n || !s_rangeCb) return;
    s_rangeIdx = idx;
    s_rangeCb(RANGE_STEPS_KM[idx]);              // main changes the range and calls ui_set_range_km(), which updates this dropdown
}
#else
static void zoom_cb(lv_event_t *e) {   // fires on PRESS (robust vs scroll-cancel on the tileview)
    (void)e;
    static uint32_t last = 0;
    const uint32_t now = lv_tick_get();
    if (now - last < 250) return;      // debounce repeated/held presses
    last = now;
    if (!s_rangeCb) return;
    const int n = (int)(sizeof(RANGE_STEPS_KM) / sizeof(RANGE_STEPS_KM[0]));
    s_rangeIdx = (s_rangeIdx + 1) % n;
    s_rangeCb(RANGE_STEPS_KM[s_rangeIdx]);
}
#endif

void ui_set_range_km(float km) {
    s_rangeKm = km;
    if (s_zoomLbl) {
        char b[20];
#if defined(RANGE_ON_STATS)
        snprintf(b, sizeof(b), "%.0f %s", dist_val(km), dist_unit());                  // plain text on the radar page now
#else
        snprintf(b, sizeof(b), LV_SYMBOL_LOOP " %.0f %s", dist_val(km), dist_unit());
#endif
        lv_label_set_text(s_zoomLbl, b);
    }
    int best = 0; float bd = 1e9f;                 // sync the cycle index to the shown range
    const int n = (int)(sizeof(RANGE_STEPS_KM) / sizeof(RANGE_STEPS_KM[0]));
    for (int i = 0; i < n; ++i) { float d = km - RANGE_STEPS_KM[i]; if (d < 0) d = -d; if (d < bd) { bd = d; best = i; } }
    s_rangeIdx = best;
#if defined(RANGE_ON_STATS)
    s_rangeSel = (bd < 0.5f) ? best : -1;          // fill a pill only when the range really is one of the steps
    range_selector_refresh();
#endif
}

// Long-press cycles the visual theme — but only if the finger never drags: cycling at
// LONG_PRESSED time meant a press that turned into a view swipe changed the theme too.
// Arm on long press, cycle on release, cancel on any drag/scroll.
static bool s_lpArmed = false;      // long-press timer passed, finger still down
static bool s_lpMoved = false;      // finger travelled past the drag threshold since the press
static lv_point_t s_lpOrigin;
// Finger travel that counts as a drag. 10 px (LVGL's scroll limit) is under 1 mm on these
// panels, less than a still fingertip drifts: on a 1.43, 3 of 15 holds were cancelled at
// 12-14 px (@h0verin, #36). A real swipe across tiles still cancels through PRESS_LOST.
#define LP_MOVE_PX 25

static void radar_press_cb(lv_event_t *e) {
    s_longPressed = false;
    s_lpArmed = false;
    s_lpMoved = false;
    lv_indev_t *indev = lv_event_get_indev(e);
    if (indev) lv_indev_get_point(indev, &s_lpOrigin);
}

static void radar_pressing_cb(lv_event_t *e) {   // any real finger travel cancels the theme cycle
    if (s_lpMoved) return;
    lv_indev_t *indev = lv_event_get_indev(e);
    if (!indev) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    const long dx = (long)p.x - s_lpOrigin.x, dy = (long)p.y - s_lpOrigin.y;
    if (dx * dx + dy * dy > (long)LP_MOVE_PX * LP_MOVE_PX) s_lpMoved = true;
}

static void radar_longpress_cb(lv_event_t *e) {   // hold passed: arm, act on release
    (void)e;
#if defined(NO_HOLD_THEME)
    return;                 // no theme cycle on this board: a slow tap is just a tap (it selects as usual)
#endif
    if (s_lpMoved) return;
    s_lpArmed = true;
    s_longPressed = true;   // the release after a hold is not a tap
}

static void radar_release_cb(lv_event_t *e) {   // still finger lifted -> cycle the theme
    (void)e;
    if (s_lpArmed && !s_lpMoved) radar::cycleTheme();
    s_lpArmed = false;
}

static void radar_presslost_cb(lv_event_t *e) {   // scroll stole the press: a swipe, not a hold
    (void)e;
    s_lpArmed = false;
}

static void radar_clicked_cb(lv_event_t *e) {
    (void)e;
    if (s_longPressed) { s_longPressed = false; return; }   // ignore the click after a long-press
    lv_indev_t *indev = lv_indev_get_act();
    if (!indev) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
#if defined(KEEP_SELECTION_ON_BG_TAP)
    // Was the card showing when the finger came down? Read it before card_hold_cancel() / refresh_card() change anything.
    const bool cardWasVisible = !lv_obj_has_flag(s_card, LV_OBJ_FLAG_HIDDEN);
#endif
    card_hold_cancel();                        // a tap is deliberate: show the card at once
#if defined(KEEP_SELECTION_ON_BG_TAP)
    // Tapping an aircraft selects it and shows its card (card_hold_cancel() above already cleared any
    // dismissal, so tapping the selected aircraft again brings a hidden card back). Tapping the background
    // while the card is showing hides the card but KEEPS the selection: the pulsing ring still marks the
    // aircraft. Tapping the background when NO card is showing (it was dismissed, or the knob is still
    // turning) clears the selection. The knob's "none" stop, or the aircraft leaving the feed, also clear it.
    const int hit = radar::hitTest(p.x, p.y);
    AcInfo cur;
    if (hit >= 0) {
        radar::select(hit);
    } else if (radar::selected(cur)) {
        if (cardWasVisible) snprintf(s_dismissedHex, sizeof(s_dismissedHex), "%s", cur.hex);
        else                radar::select(-1);
    }
#else
    radar::select(radar::hitTest(p.x, p.y));   // hit -> select; miss -> clear
#endif
    refresh_card();
}

// ----------------------------------------------------------------- list/stats
void ui_set_status(bool wifiUp, bool feedOk, int rssi, const char *clock) {
    // bar count from RSSI (dBm): the weaker the signal, the fewer lit bars
    int level;
    if      (!wifiUp)     level = 0;
    else if (rssi >= -55) level = 4;   // excellent
    else if (rssi >= -67) level = 3;   // good
    else if (rssi >= -75) level = 2;   // ok
    else                  level = 1;   // weak (connected but marginal)
    // colour: red = no WiFi, amber = connected but feed stale (no fresh data), white = healthy
    const lv_color_t col = !wifiUp ? UI_EMERG : (feedOk ? UI_INK : lv_color_hex(0xFFB23C));
    for (int i = 0; i < 4; ++i) {
        if (!s_hudBars[i]) continue;
        lv_obj_set_style_bg_color(s_hudBars[i], col, 0);
        lv_obj_set_style_bg_opa(s_hudBars[i], (i < level) ? LV_OPA_COVER : 45, 0);
    }
    if (s_hudClock && clock) lv_label_set_text(s_hudClock, clock);
}

void ui_set_battery(int pct, bool charging, bool present) {
    if (!s_hudBatt) return;
    if (!present || pct < 0) { lv_label_set_text(s_hudBatt, ""); return; }   // USB-only -> hide
    const char *sym = pct > 80 ? LV_SYMBOL_BATTERY_FULL :
                      pct > 55 ? LV_SYMBOL_BATTERY_3 :
                      pct > 35 ? LV_SYMBOL_BATTERY_2 :
                      pct > 12 ? LV_SYMBOL_BATTERY_1 : LV_SYMBOL_BATTERY_EMPTY;
    char buf[24];
    snprintf(buf, sizeof(buf), "%s%s%d", charging ? LV_SYMBOL_CHARGE : "", sym, pct);
    lv_label_set_text(s_hudBatt, buf);
    lv_obj_set_style_text_color(s_hudBatt, (pct <= 15 && !charging) ? UI_EMERG : UI_INK, 0);
}

void ui_set_date(const char *date) {
    if (s_hudDate && date) lv_label_set_text(s_hudDate, date);
}

void ui_set_netinfo(const char *line) {
    if (s_statsNet && line) lv_label_set_text(s_statsNet, line);
}

// The point the weather is for. Shown on the weather page on boards that define WEATHER_LOC_Y.
void ui_set_geo(double lat, double lon) {
    s_geoLat = lat;
    s_geoLon = lon;
    s_geoValid = true;
}

// Which provider served the last aircraft data. Shown on the Stats view so users can tell
// whether they are on airplanes.live (feeder households) or a fallback — until now that
// was only visible on the serial log, and it kept coming up in support threads.
static char s_feedHost[40] = "-";
void ui_set_feed_source(const char *host) {
    if (!host || !host[0] || host[0] == '?') { snprintf(s_feedHost, sizeof(s_feedHost), "-"); return; }
    // strip the machine prefixes so the label reads like the project name users know
    if      (strncmp(host, "api.",      4) == 0) host += 4;
    else if (strncmp(host, "opendata.", 9) == 0) host += 9;
    snprintf(s_feedHost, sizeof(s_feedHost), "%s", host);
}

// GPS indicator. state: 0 = off / no module (hidden), 1 = acquiring (amber), 2 = fix (green).
void ui_set_gps(int state, int sats, float altM) {
    if (state <= 0) {                                 // hidden when GPS auto-location is off
        if (s_hudGps)   lv_label_set_text(s_hudGps, "");
        if (s_statsGps) lv_label_set_text(s_statsGps, "");
        return;
    }
    const bool fix = (state >= 2);
    const lv_color_t col = fix ? UI_GREEN : lv_color_hex(0xFFB23C);   // amber while acquiring
    if (s_hudGps) {
        char b[16];
        snprintf(b, sizeof(b), LV_SYMBOL_GPS "%d", sats);
        lv_label_set_text(s_hudGps, b);
        lv_obj_set_style_text_color(s_hudGps, col, 0);
    }
    if (s_statsGps) {
        char s[56];
        if (fix && altM == altM) {                    // fix with a known GPS altitude
            char altS[16];
            if (s_units == 1) snprintf(altS, sizeof(altS), "%.0f m",  altM);
            else              snprintf(altS, sizeof(altS), "%.0f ft", altM * 3.28084f);
            snprintf(s, sizeof(s), LV_SYMBOL_GPS " fix  " LV_SYMBOL_BULLET "  %d sats  " LV_SYMBOL_BULLET "  %s", sats, altS);
        }
        else if (fix) snprintf(s, sizeof(s), LV_SYMBOL_GPS " fix  " LV_SYMBOL_BULLET "  %d sats", sats);
        else     snprintf(s, sizeof(s), LV_SYMBOL_GPS " acquiring  (%d sats)", sats);
        lv_label_set_text(s_statsGps, s);
        lv_obj_set_style_text_color(s_statsGps, col, 0);
    }
}

// Refresh the scrollable contact list. Rows are updated in place and only added/removed
// at the end: recreating every row (the old lv_obj_clean) reset the scroll to the top on
// every poll and deleted the row under a pressing finger, eating taps.
// A row is a plain full-width label and taps are hit-tested on the list itself: a
// button-style row (lv_list_add_btn + per-row events/styles/user_data) costs ~0.7 KB of
// LVGL's 64 KB pool and exhausts it when the list shows the full feed (60 aircraft).
static std::vector<lv_obj_t *> s_listRows;
// Whether each row currently carries s_rowEmgStyle. lv_obj_add_style() does not
// de-duplicate and the per-object style count is a 6-bit field: re-adding the style on
// every poll would overflow it after 64 refreshes and crash the radar. Touch the style
// only when a row's emergency state changes.
static std::vector<bool> s_listRowEmg;
// Shared styles (one copy each, not per-row local styles that cost pool memory per row).
// s_rowStyle reproduces the old lv_list button look: full width, a row every 42 px with
// F16, a 1 px separator underneath in the default theme's grey.
static lv_style_t s_rowStyle, s_rowEmgStyle;
static bool s_rowStylesInit = false;

// Taps land on the list container (rows are not clickable); map the point to a row.
// The aircraft is picked at touch-down, by hex: build_list rewrites rows in place on every
// poll, so mapping the row only at release could open a different plane if a poll landed
// between press and release.
static char s_listPressHex[sizeof(AcInfo::hex)];

// The list's model: the aircraft (radar::info) first, then, on boards with airport selection, the airports inside
// the scope (radar::airportInfo, nearest first). Row i of the list shows list_info(i).
static int list_total(void) { return radar::count() + radar::airportCount(); }
static bool list_info(int i, AcInfo &out) {
    const int na = radar::count();
    return i < na ? radar::info(i, out) : radar::airportInfo(i - na, out);
}
// Make row i the radar's selection: an aircraft by its index, an airport by its key.
static void list_select_row(int i) {
    const int na = radar::count();
    if (i < na) { radar::select(i); return; }
    AcInfo a;
    if (radar::airportInfo(i - na, a)) radar::selectHex(a.hex);
}

static void list_press_cb(lv_event_t *e) {
    (void)e;
    s_listPressHex[0] = '\0';
    lv_indev_t *indev = lv_indev_get_act();
    if (!indev) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    lv_area_t la, a;
    lv_obj_get_coords(s_list, &la);
    if (p.x < la.x1 || p.x > la.x2) return;
    for (size_t i = 0; i < s_listRows.size(); ++i) {
        lv_obj_get_coords(s_listRows[i], &a);
        if (p.y >= a.y1 && p.y <= a.y2 + 2) {     // +2 swallows the 2 px row gap
            AcInfo in;                              // row i shows list_info(i) (build_list)
            if (list_info((int)i, in)) snprintf(s_listPressHex, sizeof(s_listPressHex), "%s", in.hex);
            return;
        }
    }
}

static void list_tap_cb(lv_event_t *e) {
    (void)e;
    if (!s_listPressHex[0] || !radar::selectHex(s_listPressHex)) return;   // left the feed mid-press
    card_hold_cancel();                           // a list pick is deliberate: show the card at once
    refresh_card();
    lv_obj_set_tile_id(s_tv, 0, 0, LV_ANIM_ON);   // jump back to the radar
}

// ---- the aircraft list as a wheel (knob boards: LIST_WHEEL) ----
// The ring scrolls the list one row per click. The row in the middle is the focus (it sits inside a
// thin outline), rows fade with their distance from it, and a finger drag snaps to the nearest row.
// Rows stay plain labels. The only per-row cost is one opacity style on the rows near the middle,
// so the 64 KB LVGL pool is not pushed closer to the limit the build_list() comment warns about.
// The list's vertical padding lets the first and last row reach the middle, so row k is centred at
// scroll position k * pitch.
#if defined(LIST_WHEEL)
static std::vector<uint8_t> s_listRowKind;                 // what each row's icon is (AC_KIND_*), parallel to the rows
static std::vector<uint8_t> s_listRowOpa;                  // opacity last applied to each row (255 = none)

// Row text helpers. "1670 m" -> "1670m" (tighter, as in the two-line layout).
static void squeeze_spaces(char *s) {
    char *o = s;
    for (; *s; ++s) if (*s != ' ') *o++ = *s;
    *o = '\0';
}
// Copy feed text into a row. '#' starts an LVGL colour command in a recoloured label, so it must never
// come through from data.
static void plain_text(char *dst, size_t n, const char *src) {
    size_t i = 0;
    for (; src && src[i] && i + 1 < n; ++i) dst[i] = (src[i] == '#') ? '.' : src[i];
    dst[i] = '\0';
}

static float list_pitch(void) {                            // px from one row's top to the next
    if (s_listRows.size() >= 2) {
        const float p = (float)(lv_obj_get_y(s_listRows[1]) - lv_obj_get_y(s_listRows[0]));
        if (p >= 1.0f) return p;                           // rows just created have no position until LVGL lays them out
    }
    return (float)(AC_ROW_H + 2);                          // row height + the list's 2 px row gap
}

static int list_centre_row(void) {                         // the row currently in the middle
    const int n = (int)s_listRows.size();
    if (n == 0) return 0;
    const int i = (int)lroundf((float)lv_obj_get_scroll_y(s_list) / list_pitch());
    return i < 0 ? 0 : (i >= n ? n - 1 : i);
}

// Fade rows with their distance from the middle. Only rows near it can be on screen, so only those
// are touched, and a row is restyled only when its opacity moved enough to matter.
static void list_wheel_apply(void) {
    const int n = (int)s_listRows.size();
    if (n == 0 || s_listRowOpa.size() != s_listRows.size()) return;
    const float centre = (float)lv_obj_get_scroll_y(s_list) / list_pitch();   // fractional row index in the middle
    int lo = (int)floorf(centre) - 5, hi = (int)ceilf(centre) + 5;
    if (lo < 0) lo = 0;
    if (hi > n - 1) hi = n - 1;
    for (int i = lo; i <= hi; ++i) {
        const float d = fabsf((float)i - centre);
        int opa = 255 - (int)(62.0f * d);                  // 255 in the middle, ~193, ~131, ~69 further out
        if (opa < 40) opa = 40;
        const int cur = (int)s_listRowOpa[i];
        if ((opa > cur ? opa - cur : cur - opa) < 4) continue;
        lv_obj_set_style_opa(s_listRows[i], (lv_opa_t)opa, 0);
        s_listRowOpa[i] = (uint8_t)opa;
    }
}

static void list_scroll_cb(lv_event_t *e) {
    (void)e;
    list_wheel_apply();
}

// Sync, list to radar: when the list comes to rest (a finger drag settling on a row, or the knob's
// scroll arriving) the aircraft in the middle becomes the selected one. The knob path has already
// selected its target, so this is then a no-op.
static void list_scroll_end_cb(lv_event_t *e) {
    (void)e;
    if (!s_tv || lv_tileview_get_tile_act(s_tv) != s_tileList || s_listRows.empty()) return;
    const int c = list_centre_row();
    AcInfo centre, cur;
    list_info(c, centre);
    if (radar::selected(cur) && strcmp(cur.hex, centre.hex) == 0) return;   // already the selected one
    list_select_row(c);
    card_hold_for_list();
}

// ---- list icons ----
// An icon at the right of each row, spanning both lines of text: an ordinary plane, a military jet, or a helicopter.
// They are drawn in ONE pass over the whole list (LV_EVENT_DRAW_POST), a few polygons each, so they cost
// no objects per row and nothing from the 64 KB LVGL pool. They are simple original shapes in a +-8 px
// box, drawn nose-up (the jet is then turned 45 degrees). LVGL's polygon fill wants CONVEX pieces, so
// each icon is several. Coordinates are x right, y down, relative to the icon's centre.
// Drawn at twice their design size (the +-8 design box becomes 32 px), so each spans both lines of text.
static const float ICON_SCALE = 2.0f;
struct IconPt { float x, y; };
static const IconPt kPlaneBody[]  = { {0, -8}, {1.8f, -5}, {1.8f, 5}, {1, 8}, {-1, 8}, {-1.8f, 5}, {-1.8f, -5} };
static const IconPt kPlaneWingR[] = { {1.8f, -2}, {8, 3}, {8, 5}, {1.8f, 2} };
static const IconPt kPlaneWingL[] = { {-1.8f, -2}, {-8, 3}, {-8, 5}, {-1.8f, 2} };
static const IconPt kPlaneTailR[] = { {1, 5}, {4, 7.5f}, {4, 8}, {1, 8} };
static const IconPt kPlaneTailL[] = { {-1, 5}, {-4, 7.5f}, {-4, 8}, {-1, 8} };

static const IconPt kJetBody[]    = { {0, -7}, {1.6f, -3}, {1.6f, 6}, {-1.6f, 6}, {-1.6f, -3} };
static const IconPt kJetWingR[]   = { {1.6f, -1}, {6.5f, 6}, {1.6f, 5} };
static const IconPt kJetWingL[]   = { {-1.6f, -1}, {-6.5f, 6}, {-1.6f, 5} };
static const IconPt kJetCanardR[] = { {1.6f, -4.5f}, {3.5f, -3}, {1.6f, -3} };
static const IconPt kJetCanardL[] = { {-1.6f, -4.5f}, {-3.5f, -3}, {-1.6f, -3} };

// Helicopter, side view, facing right: cabin, tail boom and fin as polygons; rotor, mast and skids as lines.
static const IconPt kHeliCabin[]  = { {-1, -3}, {4, -3}, {7, 0}, {6, 3}, {-1, 3} };
static const IconPt kHeliBoom[]   = { {-8, -1}, {-1, -1}, {-1, 1}, {-8, 1} };
static const IconPt kHeliFin[]    = { {-8, -1}, {-6, -1}, {-8, -4} };

static void icon_poly(lv_draw_ctx_t *d, const lv_draw_rect_dsc_t *dsc, float cx, float cy, float rot,
                      const IconPt *p, int n) {
    lv_point_t pts[8];
    const float c = cosf(rot), s = sinf(rot);
    for (int i = 0; i < n && i < 8; ++i) {
        const float px = p[i].x * ICON_SCALE, py = p[i].y * ICON_SCALE;
        pts[i].x = (lv_coord_t)lroundf(cx + px * c - py * s);
        pts[i].y = (lv_coord_t)lroundf(cy + px * s + py * c);
    }
    lv_draw_polygon(d, dsc, pts, (uint16_t)(n < 8 ? n : 8));
}
#define ICON_POLY(arr) icon_poly(d, &pd, cx, cy, rot, arr, (int)(sizeof(arr) / sizeof(arr[0])))

static void icon_line(lv_draw_ctx_t *d, const lv_draw_line_dsc_t *ld, float cx, float cy,
                      float x1, float y1, float x2, float y2) {
    lv_point_t a = { (lv_coord_t)lroundf(cx + x1 * ICON_SCALE), (lv_coord_t)lroundf(cy + y1 * ICON_SCALE) };
    lv_point_t b = { (lv_coord_t)lroundf(cx + x2 * ICON_SCALE), (lv_coord_t)lroundf(cy + y2 * ICON_SCALE) };
    lv_draw_line(d, ld, &a, &b);
}

#if defined(AIRPORT_SELECT)
// A rectangle in the icons' design units (x right, y down, from the icon's centre), for the airport building.
static void icon_rect(lv_draw_ctx_t *d, const lv_draw_rect_dsc_t *dsc, float cx, float cy,
                      float x1, float y1, float x2, float y2) {
    lv_area_t a = { (lv_coord_t)lroundf(cx + x1 * ICON_SCALE), (lv_coord_t)lroundf(cy + y1 * ICON_SCALE),
                    (lv_coord_t)(lroundf(cx + x2 * ICON_SCALE) - 1), (lv_coord_t)(lroundf(cy + y2 * ICON_SCALE) - 1) };
    lv_draw_rect(d, dsc, &a);
}
#endif

static void list_icons_cb(lv_event_t *e) {
    lv_draw_ctx_t *d = lv_event_get_draw_ctx(e);
    const int n = (int)s_listRows.size();
    if (!d || n == 0 || s_listRowKind.size() != s_listRows.size() || s_listRowOpa.size() != s_listRows.size()) return;
    lv_area_t la;
    lv_obj_get_coords(s_list, &la);
    const int c = list_centre_row();
    const float centreF = (float)lv_obj_get_scroll_y(s_list) / list_pitch();   // fractional row index in the middle
    for (int i = c - 4; i <= c + 4; ++i) {                      // only rows near the middle can be on screen
        if (i < 0 || i >= n) continue;
        lv_area_t ra;
        lv_obj_get_coords(s_listRows[i], &ra);
        if (ra.y2 < la.y1 || ra.y1 > la.y2) continue;
        lv_color_t col = s_listRowEmg[i] ? UI_EMERG : UI_INK;
#if defined(AIRPORT_SELECT)
        if (s_listRowKind[i] == AC_KIND_AIRPORT) col = lv_color_hex(AIRPORT_MARK_HEX);   // the same colour as its cross on the scope
#endif
        // Fainter than the row's own text for every row but the outlined one: full strength in the middle,
        // down to AC_ICON_FAINT_PCT of the row's fade one row away. Smooth in between, so a scrolling wheel
        // brightens an icon as its row arrives instead of snapping.
        const float dRow = fabsf((float)i - centreF);
        const float faint = 1.0f - (1.0f - AC_ICON_FAINT_PCT / 100.0f) * (dRow < 1.0f ? dRow : 1.0f);
        const lv_opa_t opa = (lv_opa_t)lroundf((float)s_listRowOpa[i] * faint);
        lv_draw_rect_dsc_t pd;
        lv_draw_rect_dsc_init(&pd);
        pd.bg_color = col;
        pd.bg_opa = opa;
        pd.border_width = 0;
        // At the right, centred on the row's height so it spans both lines of text; AC_ICON_CX keeps it
        // toward the middle of the row, clear of the glass's curve on the rows above and below the focus.
        const float cx = (float)(ra.x2 - AC_ICON_CX), cy = (float)(ra.y1 + AC_ROW_H / 2);
        float rot = 0.0f;
        switch (s_listRowKind[i]) {
        case AC_KIND_HELI: {
            ICON_POLY(kHeliCabin); ICON_POLY(kHeliBoom); ICON_POLY(kHeliFin);
            lv_draw_line_dsc_t ld;
            lv_draw_line_dsc_init(&ld);
            ld.color = col;
            ld.opa = opa;
            ld.width = 2;                                       // 1 px at design size, doubled with the icon
            icon_line(d, &ld, cx, cy, -8, -5, 8, -5);           // rotor
            icon_line(d, &ld, cx, cy, 0, -5, 0, -3);            // mast
            icon_line(d, &ld, cx, cy, -2, 5, 6, 5);             // skid
            icon_line(d, &ld, cx, cy, 0, 3, 0, 5);              // struts
            icon_line(d, &ld, cx, cy, 4, 3, 4, 5);
            break;
        }
        case AC_KIND_MIL:
            rot = 0.7853982f;                                   // pointing up and to the right (45 degrees)
            ICON_POLY(kJetBody); ICON_POLY(kJetWingR); ICON_POLY(kJetWingL);
            ICON_POLY(kJetCanardR); ICON_POLY(kJetCanardL);
            break;
#if defined(AIRPORT_SELECT)
        case AC_KIND_AIRPORT: {                                 // a terminal building with its control tower
            lv_draw_rect_dsc_t wd;                              // windows: the list panel's own colour, cut out of the building
            lv_draw_rect_dsc_init(&wd);
            wd.bg_color = lv_color_hex(0x05100A);
            wd.bg_opa = opa;
            wd.border_width = 0;
            icon_rect(d, &pd, cx, cy, -8.0f, 0.0f, 3.0f, 7.0f);          // the terminal hall
            icon_rect(d, &pd, cx, cy, 4.0f, -4.0f, 6.0f, 7.0f);          // the tower shaft
            icon_rect(d, &pd, cx, cy, 2.5f, -8.0f, 7.5f, -4.0f);         // the tower cab, wider than the shaft
            icon_rect(d, &wd, cx, cy, -6.5f, 2.0f, -5.0f, 3.5f);         // hall windows
            icon_rect(d, &wd, cx, cy, -3.5f, 2.0f, -2.0f, 3.5f);
            icon_rect(d, &wd, cx, cy, -0.5f, 2.0f, 1.0f, 3.5f);
            icon_rect(d, &wd, cx, cy, 3.5f, -7.0f, 6.5f, -5.5f);         // the cab's window
            break;
        }
#endif
        default:
            ICON_POLY(kPlaneBody); ICON_POLY(kPlaneWingR); ICON_POLY(kPlaneWingL);
            ICON_POLY(kPlaneTailR); ICON_POLY(kPlaneTailL);
            break;
        }
    }
}

// The knob acts on the list only while the list is the tile on screen and not mid-swipe.
bool ui_list_active(void) {
    return s_tv && s_list && lv_tileview_get_tile_act(s_tv) == s_tileList && !lv_obj_is_scrolling(s_tv);
}

// Move the focus by `steps` rows (+ = down, towards the farther aircraft). False when already at an end.
bool ui_list_scroll(int steps) {
    const int n = (int)s_listRows.size();
    if (!s_list || n == 0 || steps == 0) return false;
    const int from = list_centre_row();                    // start from where the list really is (a finger may have moved it)
    int to = from + steps;
    if (to < 0) to = 0;
    if (to > n - 1) to = n - 1;
    if (to == from) return false;
    lv_obj_scroll_to_y(s_list, lv_obj_get_y(s_listRows[to]), LV_ANIM_ON);
    list_select_row(to);                                   // sync, list to radar: the focused row IS the selected aircraft (or airport)
    card_hold_for_list();                                  // selected NOW (not at scroll end) so a poll mid-scroll cannot pull the list back
    return true;
}
#else
bool ui_list_active(void) { return false; }
bool ui_list_scroll(int) { return false; }
#endif

#if defined(AIRPORT_SELECT) && defined(LIST_WHEEL)
// An airport's two lines in the list:
//   Edinburgh
//   EDI   LOCAL 14:32
// Line 1 is the airport's name (the city when it has none), cut to what fits on one line: a longer line would
// wrap and push line 2 out of the row.
static void airport_row_text(const AcInfo &in, char *txt, size_t n) {
    APInfo a;
    if (!airports_info_by_index(atoi(in.hex + 1), &a)) { snprintf(txt, n, "%s", in.call); return; }
    char name[48], code[8], timeS[8] = "--:--";
    plain_text(name, sizeof(name), a.name[0] ? a.name : a.place);
    fold_ascii(name);
    if (strlen(name) > 28) {                                       // too long for the row: cut it and say so with ".."
        int k = 26;
        while (k > 0 && name[k - 1] == ' ') --k;
        name[k] = '.';
        name[k + 1] = '.';
        name[k + 2] = 0;
    }
    plain_text(code, sizeof(code), a.iata[0] ? a.iata : a.icao);
    int hh = 0, mm = 0, off = 0;
    const time_t now = time(nullptr);
    if (now > 1700000000 && airports_local_time(a, (int64_t)now, &hh, &mm, &off)) snprintf(timeS, sizeof(timeS), "%02d:%02d", hh, mm);
    snprintf(txt, n, "#EAFFF3 %s#\n%s   LOCAL %s", name, code, timeS);
}
#endif

static void build_list(void) {
    if (!s_list) return;
    if (!s_rowStylesInit) {
        lv_style_init(&s_rowStyle);
        lv_style_set_width(&s_rowStyle, lv_pct(100));
        lv_style_set_pad_hor(&s_rowStyle, 13);
        lv_style_set_pad_ver(&s_rowStyle, 10);
#if defined(LIST_WHEEL)
        // A fixed row height (two lines). LV_LABEL_LONG_DOT only truncates a label with a FIXED height;
        // a content-sized one grows instead, which spilled out of the focus box.
        lv_style_set_height(&s_rowStyle, AC_ROW_H);
        lv_style_set_pad_hor(&s_rowStyle, 10);                        // more room for the long second line
        lv_style_set_pad_right(&s_rowStyle, AC_ICON_PAD);             // ...but a strip at the right for the icon, which spans both lines
        lv_style_set_pad_ver(&s_rowStyle, 6);                         // two lines (2 x 16 px + 2 px gap) fit the 48 px row
        lv_style_set_text_font(&s_rowStyle, F14());                   // the worst second line is ~290 px at size 14
        lv_style_set_text_line_space(&s_rowStyle, 2);
        lv_style_set_text_align(&s_rowStyle, LV_TEXT_ALIGN_CENTER);   // symmetric inside the round glass
#endif
        lv_style_set_border_side(&s_rowStyle, LV_BORDER_SIDE_BOTTOM);
        lv_style_set_border_width(&s_rowStyle, 1);
        lv_style_set_border_color(&s_rowStyle, lv_color_hex(0xE0E0E0));
        lv_style_init(&s_rowEmgStyle);   // emergency rows only: red text (the rest inherits)
        lv_style_set_text_color(&s_rowEmgStyle, UI_EMERG);
        s_rowStylesInit = true;
    }
    const int n = list_total();                                   // the aircraft, then the airports inside the scope
    if (s_listEmptyLbl) {                                         // nothing to list at all: say so, rather than show a blank page
        if (n == 0) lv_obj_clear_flag(s_listEmptyLbl, LV_OBJ_FLAG_HIDDEN);
        else        lv_obj_add_flag(s_listEmptyLbl, LV_OBJ_FLAG_HIDDEN);
    }
#if defined(LIST_WHEEL)
    AcInfo selInfo;
    const bool haveSel = radar::selected(selInfo);                // the aircraft selected on the radar (or by this list)
    int selIdx = -1;                                              // ...and where the sort put it this time
#endif
    for (int i = 0; i < n; ++i) {
        AcInfo in;
        list_info(i, in);
#if defined(LIST_WHEEL)
        if (haveSel && strcmp(in.hex, selInfo.hex) == 0) selIdx = i;
#endif
        char altS[16], txt[112];
        fmt_alt(altS, sizeof(altS), in.altFt, in.onGround);
#if defined(LIST_WHEEL)
        // Two lines per aircraft, in ONE label (the 64 KB LVGL pool is tight):
        //   QFA537   B738   DIST 2.4km
        //   ALT 1670m  SPD 156km/h
        // (DIST is on line 1 so line 2 is short and the icon can sit at the right spanning both lines.)
        // Units follow the user's unit setting through the same helpers as the detail card. Line 1 is
        // brighter through LVGL's inline recolour; an emergency row skips it and stays all red.
        char spdS[16], c1[16], ty[12], head[64];
        squeeze_spaces(altS);                                     // "1670 m" -> "1670m"
        fmt_spd(spdS, sizeof(spdS), in.gsKt);
        squeeze_spaces(spdS);                                     // "156 km/h" -> "156km/h"
        plain_text(c1, sizeof(c1), in.call[0] ? in.call : in.hex);
        plain_text(ty, sizeof(ty), in.type);
        if (ty[0]) snprintf(head, sizeof(head), "%s   %s   DIST %.1f%s", c1, ty, dist_val(in.distKm), dist_unit());
        else       snprintf(head, sizeof(head), "%s   DIST %.1f%s", c1, dist_val(in.distKm), dist_unit());
#if defined(AIRPORT_SELECT)
        if (in.kind == AC_KIND_AIRPORT) airport_row_text(in, txt, sizeof(txt));
        else
#endif
        snprintf(txt, sizeof(txt), "%s%s%s\nALT %s  SPD %s",
                 in.emergency ? "" : "#EAFFF3 ", head, in.emergency ? "" : "#", altS, spdS);
#else
        snprintf(txt, sizeof(txt), "%-8.8s  %-8s %4.1f %s",
                 in.call[0] ? in.call : in.hex, altS, dist_val(in.distKm), dist_unit());
#endif
        if (i < (int)s_listRows.size()) {          // existing row: just refresh its content
            lv_obj_t *l = s_listRows[i];
            lv_label_set_text(l, txt);
#if defined(LIST_WHEEL)
            s_listRowKind[i] = in.kind;                // the icon follows the aircraft now in this row
#endif
            if (s_listRowEmg[i] != in.emergency) {
                if (in.emergency) lv_obj_add_style(l, &s_rowEmgStyle, 0);
                else              lv_obj_remove_style(l, &s_rowEmgStyle, 0);
                s_listRowEmg[i] = in.emergency;
            }
        } else {                                   // new row: append at the end
            lv_obj_t *l = lv_label_create(s_list);
            lv_obj_add_style(l, &s_rowStyle, 0);
            // The width as a number, not the style's 100%. A percentage is only worked out at the next layout pass,
            // and LV_LABEL_LONG_DOT decides where to cut at the moment the text is set. The first time the list is
            // built its rows are made before any layout has run, so the label saw no room and showed only "..."
            // until the next data refresh set the text again, a few seconds later. (Reading the container's content
            // width runs its layout first, so the number is the real one.)
            lv_obj_set_width(l, lv_obj_get_content_width(s_list));
            lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);   // fixed width: a long line ends in '...'
#if defined(LIST_WHEEL)
            lv_label_set_recolor(l, true);                 // line 1 is brighter (inline colour markup); on BEFORE the text, so the cut is measured without the markup
#endif
            lv_label_set_text(l, txt);
            if (in.emergency) lv_obj_add_style(l, &s_rowEmgStyle, 0);
            s_listRows.push_back(l);
            s_listRowEmg.push_back(in.emergency);
#if defined(LIST_WHEEL)
            lv_obj_add_flag(l, LV_OBJ_FLAG_SNAPPABLE);     // a finger drag settles on a row
            s_listRowOpa.push_back(255);
            s_listRowKind.push_back(in.kind);
#endif
        }
    }
    // Surplus rows go from the end — safe mid-press: the press lives on the list container,
    // and list_press_cb already took the pressed plane's hex, not a row pointer.
    for (int i = (int)s_listRows.size() - 1; i >= n; --i) {
        lv_obj_del(s_listRows[i]);
        s_listRows.erase(s_listRows.begin() + i);
        s_listRowEmg.erase(s_listRowEmg.begin() + i);
#if defined(LIST_WHEEL)
        s_listRowOpa.erase(s_listRowOpa.begin() + i);
        s_listRowKind.erase(s_listRowKind.begin() + i);
#endif
    }
#if defined(LIST_WHEEL)
    // Sync, radar to list: the selected aircraft sits in the middle of the wheel and STAYS there. The
    // list is sorted nearest-first, so a poll can move the aircraft to another row; follow it instead of
    // leaving whoever now occupies the old row under the outline. Not while a finger is moving the list.
    if (selIdx >= 0 && selIdx < (int)s_listRows.size() && !lv_obj_is_scrolling(s_list)) {
        lv_obj_update_layout(s_list);              // rows created in this pass need a position first
        if (list_centre_row() != selIdx)
            lv_obj_scroll_to_y(s_list, lv_obj_get_y(s_listRows[selIdx]), LV_ANIM_OFF);
    }
    list_wheel_apply();                            // new rows start opaque: fade them by their distance from the middle
#endif
}

static void build_stats(void) {
#if defined(HAS_THEME_SELECTOR)
    theme_selector_refresh();                   // the Settings page's Theme row shows the active theme (the long-press and the config page change it too)
#endif
    if (!s_statsLbl) return;
    const int n = radar::count();
    int emg = 0;
    float nearest = 1e9f, highest = -1e9f;
    char nearestCall[12] = "-";
    for (int i = 0; i < n; ++i) {
        AcInfo in;
        radar::info(i, in);
        if (in.emergency) emg++;
        if (in.distKm < nearest) { nearest = in.distKm; snprintf(nearestCall, sizeof(nearestCall), "%s", in.call[0] ? in.call : in.hex); }
        if (!in.onGround && in.altFt > highest) highest = in.altFt;
    }
    char altH[16];
    fmt_alt(altH, sizeof(altH), (highest > -1e8f) ? highest : 0.0f, false);
    char st[260];
    snprintf(st, sizeof(st),
             "Aircraft   %d\n"
             "Emergency  %d\n"
             "Nearest    %s\n"
             "           %.1f %s\n"
             "Highest    %s\n"
             "Range      %.0f %s\n"
             "Feed       %s",
             n, emg, n ? nearestCall : "-", dist_val(n ? nearest : 0.0f), dist_unit(),
             altH, dist_val(s_rangeKm), dist_unit(), s_feedHost);
    lv_label_set_text(s_statsLbl, st);
}

#if WX_VIEW_D != WX_RADAR_SIZE
// The weather picture, scaled ONCE from WX_RADAR_SIZE down to WX_VIEW_D (see the canvas comment in
// ui_create). It lives in PSRAM (about 150 KB) and is rebuilt only when a new picture arrives or the
// mode changes, so showing it, and every frame of a swipe, is a plain copy.
static uint16_t       *s_wxScaled = nullptr;
static const uint16_t *s_wxScaledFrom = nullptr;       // the source buffer, version and mode that s_wxScaled holds
static uint32_t        s_wxScaledVer = 0;
static int             s_wxScaledMode = -1;

static uint16_t *wx_alloc_scaled(void) {
    const size_t bytes = (size_t)WX_VIEW_D * WX_VIEW_D * sizeof(uint16_t);
#if defined(ESP_PLATFORM)
    return (uint16_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
#else
    return (uint16_t *)malloc(bytes);
#endif
}

// Bilinear downscale of an RGB565 picture (LV_COLOR_16_SWAP is 0, so the pixels are plain RGB565).
// Weights are in 1/256ths; per channel the horizontal blend on both rows, then the vertical one.
static void wx_prescale(const uint16_t *src, uint16_t *dst) {
    const int S = WX_RADAR_SIZE, D = WX_VIEW_D;
    static int cx0[WX_VIEW_D], cx1[WX_VIEW_D], cxw[WX_VIEW_D];      // per output column: two source columns and the second one's weight
    for (int x = 0; x < D; ++x) {
        const float fx = ((float)x + 0.5f) * (float)S / (float)D - 0.5f;
        int i0 = (int)floorf(fx);
        int w = (int)lroundf((fx - (float)i0) * 256.0f);
        int i1 = i0 + 1;
        if (i0 < 0) i0 = 0;
        if (i0 > S - 1) i0 = S - 1;
        if (i1 > S - 1) i1 = S - 1;
        if (w < 0) w = 0;
        if (w > 256) w = 256;
        cx0[x] = i0; cx1[x] = i1; cxw[x] = w;
    }
    for (int y = 0; y < D; ++y) {
        const float fy = ((float)y + 0.5f) * (float)S / (float)D - 0.5f;
        int j0 = (int)floorf(fy);
        int wy = (int)lroundf((fy - (float)j0) * 256.0f);
        int j1 = j0 + 1;
        if (j0 < 0) j0 = 0;
        if (j0 > S - 1) j0 = S - 1;
        if (j1 > S - 1) j1 = S - 1;
        if (wy < 0) wy = 0;
        if (wy > 256) wy = 256;
        const uint16_t *r0 = src + (size_t)j0 * S;
        const uint16_t *r1 = src + (size_t)j1 * S;
        uint16_t *o = dst + (size_t)y * D;
        for (int x = 0; x < D; ++x) {
            const uint16_t a = r0[cx0[x]], b = r0[cx1[x]], c = r1[cx0[x]], d = r1[cx1[x]];
            const int wx = cxw[x];
            auto ch = [&](int sh, int mask) -> int {
                const int top = ((a >> sh) & mask) * (256 - wx) + ((b >> sh) & mask) * wx;
                const int bot = ((c >> sh) & mask) * (256 - wx) + ((d >> sh) & mask) * wx;
                return (top * (256 - wy) + bot * wy) >> 16;
            };
            o[x] = (uint16_t)((ch(11, 31) << 11) | (ch(5, 63) << 5) | ch(0, 31));
        }
    }
}
#endif

static void build_weather(void) {
    if (!s_weatherNow || !s_weatherMeta || !s_weatherDays || !s_wxFooter) return;
    WeatherSnapshot w;
    if (!weather_get(w)) {
        lv_label_set_text(s_weatherNow, "Forecast unavailable");
        lv_label_set_text(s_weatherMeta, "Waiting for WiFi data...");
        lv_label_set_text(s_wxFooter, "WEATHER DATA PENDING");
        lv_label_set_text(s_weatherDays, "");
    } else {
        char now[96];
        snprintf(now, sizeof(now), "%.0f %s\n%s", weather_temp(w.tempC),
                 weather_temp_unit(), weather_condition(w.code));
        lv_label_set_text(s_weatherNow, now);
        char meta[128];
        snprintf(meta, sizeof(meta), "Feels %.0f %s   Humidity %d%%\nWind %.0f %s  %s   Updated %s",
                 weather_temp(w.feelsC), weather_temp_unit(), w.humidity,
                 weather_wind(w.windKmh), weather_wind_unit(), cardinal((float)w.windDeg), w.updated);
        lv_label_set_text(s_weatherMeta, meta);

        char footer[96];
        snprintf(footer, sizeof(footer), "%.0f %s   %s", weather_temp(w.tempC),
                 weather_temp_unit(), weather_condition(w.code));
        lv_label_set_text(s_wxFooter, footer);
        char wxmeta[96];
        snprintf(wxmeta, sizeof(wxmeta), "WIND %s %.0f %s   HUM %d%%",
                 cardinal((float)w.windDeg), weather_wind(w.windKmh), weather_wind_unit(), w.humidity);
        lv_label_set_text(s_wxMeta, wxmeta);

        char current[24];
        snprintf(current, sizeof(current), "%.0f %s", weather_temp(w.tempC), weather_temp_unit());
        lv_label_set_text(s_fcCurrent, current);
        lv_label_set_text(s_fcCondition, weather_condition(w.code));
        lv_label_set_text(s_fcMetricValue[0], current);
        char hum[16]; snprintf(hum, sizeof(hum), "%d%%", w.humidity);
        lv_label_set_text(s_fcMetricValue[1], hum);
        char wind[28]; snprintf(wind, sizeof(wind), "%s %.0f %s", cardinal((float)w.windDeg),
                                weather_wind(w.windKmh), weather_wind_unit());
        lv_label_set_text(s_fcMetricValue[2], wind);
        char updated[24]; snprintf(updated, sizeof(updated), "UPDATED %s", w.updated);
        lv_label_set_text(s_fcUpdated, updated);

        for (int col = 0; col < 3; ++col) {
            const int i = col + 1;
            if (i < w.dayCount) {
                lv_label_set_text(s_fcDay[col], weather_day_name(w.days[i].date));
                lv_label_set_text(s_fcDayCondition[col], weather_condition(w.days[i].code));
                char temps[28];
                snprintf(temps, sizeof(temps), "%.0f / %.0f %s",
                         weather_temp(w.days[i].tempMaxC), weather_temp(w.days[i].tempMinC), weather_temp_unit());
                lv_label_set_text(s_fcDayTemp[col], temps);
                char chance[20]; snprintf(chance, sizeof(chance), "RAIN %d%%", w.days[i].rainChance);
                lv_label_set_text(s_fcDayRain[col], chance);
            } else {
                lv_label_set_text(s_fcDay[col], "-");
                lv_label_set_text(s_fcDayCondition[col], "");
                lv_label_set_text(s_fcDayTemp[col], "");
                lv_label_set_text(s_fcDayRain[col], "");
            }
        }

        char days[320] = "";
        for (int i = 1; i < w.dayCount && i < 4; ++i) {
            char row[104];
            snprintf(row, sizeof(row), "%-3s  %-14s  %2.0f/%2.0f %s  %3d%%\n",
                     weather_day_name(w.days[i].date), weather_condition(w.days[i].code),
                     weather_temp(w.days[i].tempMaxC), weather_temp(w.days[i].tempMinC),
                     weather_temp_unit(), w.days[i].rainChance);
            strncat(days, row, sizeof(days) - strlen(days) - 1);
        }
        lv_label_set_text(s_weatherDays, days);
    }

    const uint16_t *radarPixels = nullptr, *cloudPixels = nullptr;
    uint32_t frameTime = 0, version = 0;
    double rlat = 0, rlon = 0;
    const bool cloudMode = s_weatherMode == WEATHER_CLOUDS;
    const bool forecastMode = s_weatherMode == WEATHER_FORECAST;
    bool haveImage = false;
    if (cloudMode)
        haveImage = cloud_image_front(&cloudPixels, &frameTime, &rlat, &rlon, &version);
    else
        haveImage = wx_radar_front(&radarPixels, &frameTime, &rlat, &rlon, &version);
    const uint16_t *pixels = cloudMode ? cloudPixels : radarPixels;
    const uint16_t *shown = pixels;                        // what the canvas will display
    int shownSize = WX_RADAR_SIZE;
#if WX_VIEW_D != WX_RADAR_SIZE
    if (haveImage && pixels) {
        if (!s_wxScaled) s_wxScaled = wx_alloc_scaled();
        if (s_wxScaled) {
            const int mode = cloudMode ? 1 : 0;
            if (s_wxScaledFrom != pixels || s_wxScaledVer != version || s_wxScaledMode != mode) {
                wx_prescale(pixels, s_wxScaled);           // once per new picture; every later frame is a plain copy
                s_wxScaledFrom = pixels; s_wxScaledVer = version; s_wxScaledMode = mode;
            }
            shown = s_wxScaled;
            shownSize = WX_VIEW_D;
        } else {
            shown = nullptr;                               // no memory for the scaled copy: no picture, not a wrongly sized one
        }
    }
#endif
    if (haveImage && shown && s_wxCanvas) {
        lv_canvas_set_buffer(s_wxCanvas, (void *)shown, shownSize, shownSize, LV_IMG_CF_TRUE_COLOR);
        lv_obj_clear_flag(s_wxCanvas, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_wxStatus, LV_OBJ_FLAG_HIDDEN);
        lv_obj_invalidate(s_wxCanvas);
        char iata[4]; float d = 0, b = 0;
        if (airports_nearest_iata(rlat, rlon, 200.0f, iata, &d, &b)) {
            char apt[64];
            snprintf(apt, sizeof(apt), "O  %s   %.0f %s %s", iata, dist_val(d), dist_unit(), cardinal(b));
            lv_label_set_text(s_wxAirport, apt);
        } else lv_label_set_text(s_wxAirport, "RADAR CENTRE");
        char stamp[6] = "--:--";
        time_t ft = (time_t)frameTime; struct tm ti;
        if (frameTime && localtime_r(&ft, &ti)) snprintf(stamp, sizeof(stamp), "%02d:%02d", ti.tm_hour, ti.tm_min);
        char attr[64];
        snprintf(attr, sizeof(attr), cloudMode ? "SAT %s  |  EUMETSAT" : "RADAR %s  |  RAINVIEWER", stamp);
        lv_label_set_text(s_wxAttrib, attr);
    } else {
        if (s_wxCanvas) lv_obj_add_flag(s_wxCanvas, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_wxStatus, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(s_wxAirport, "RADAR CENTRE");
        lv_label_set_text(s_wxAttrib, cloudMode ? "WAITING FOR SATELLITE DATA" : "WAITING FOR RADAR DATA");
    }

    lv_obj_t *forecastObjs[] = {
        s_fcCurrent, s_fcCondition, s_fcUpdated,
        s_fcMetricName[0], s_fcMetricName[1], s_fcMetricName[2],
        s_fcMetricValue[0], s_fcMetricValue[1], s_fcMetricValue[2],
        s_fcDay[0], s_fcDay[1], s_fcDay[2],
        s_fcDayCondition[0], s_fcDayCondition[1], s_fcDayCondition[2],
        s_fcDayTemp[0], s_fcDayTemp[1], s_fcDayTemp[2],
        s_fcDayRain[0], s_fcDayRain[1], s_fcDayRain[2]
    };
    lv_obj_t *radarObjs[] = { s_wxCanvas, s_wxStatus, s_wxAirport, s_wxFooter, s_wxMeta,
                              s_wxAttrib, s_wxNorth, s_wxCenter, s_wxRange,
                              s_wxRings[0], s_wxRings[1], s_wxRings[2] };
    for (lv_obj_t *o : forecastObjs) if (o) {
        if (forecastMode) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
    for (lv_obj_t *o : radarObjs) if (o) {
        if (forecastMode) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
#if defined(WEATHER_NO_AIRPORT)
    // The "nearest airport to the radar centre" label sits above the picture, which on a short round glass
    // is partly above the screen (it showed as clipped text at the top). It is re-shown by the loop above
    // on every rebuild, so it is hidden again here.
    if (s_wxAirport) lv_obj_add_flag(s_wxAirport, LV_OBJ_FLAG_HIDDEN);
#endif
    if (!forecastMode && haveImage) lv_obj_add_flag(s_wxStatus, LV_OBJ_FLAG_HIDDEN);
    if (!forecastMode && !haveImage) lv_obj_add_flag(s_wxCanvas, LV_OBJ_FLAG_HIDDEN);
#if defined(CLOUD_RADIUS_KM)
    {   // the outer ring is the picture's real radius: the satellite window's own, or the rain radar's 75 km
        char rl[12];
        snprintf(rl, sizeof(rl), "%d KM", cloudMode ? (int)CLOUD_RADIUS_KM : 75);
        lv_label_set_text(s_wxRange, rl);
    }
#else
    lv_label_set_text(s_wxRange, cloudMode ? "200 KM" : "75 KM");
#endif
    lv_label_set_text(s_weatherModeLbl,
        s_weatherMode == WEATHER_RADAR ? "CLOUDS" :
        s_weatherMode == WEATHER_CLOUDS ? "3-DAY FORECAST" : "WX RADAR");
    if (s_weatherTitle) lv_label_set_text(s_weatherTitle,
        s_weatherMode == WEATHER_RADAR ? "WX RADAR" :
        s_weatherMode == WEATHER_CLOUDS ? "SAT CLOUDS" : "WEATHER");
#if defined(WEATHER_LOC_Y)
    if (s_wxLoc) {
        // Where this page is about: the radar/cloud picture's own centre when one is showing, otherwise the
        // home position main gave us (the forecast is for the home position).
        double lat = s_geoLat, lon = s_geoLon;
        bool have = s_geoValid;
        if (haveImage && !forecastMode) { lat = rlat; lon = rlon; have = true; }
        if (!have) {
            lv_label_set_text(s_wxLoc, "LOCATION UNKNOWN");
        } else {
            char ap[48] = "";
            char iata[4]; float d = 0, b = 0;
            if (airports_nearest_iata(lat, lon, 200.0f, iata, &d, &b))
                snprintf(ap, sizeof(ap), "  |  %s %.0f %s %s", iata, dist_val(d), dist_unit(), cardinal(b));
            char loc[96];
            // "\xC2\xB0" is the UTF-8 degree sign (see weather_temp_unit)
            snprintf(loc, sizeof(loc), "%.2f\xC2\xB0%c  %.2f\xC2\xB0%c%s",
                     fabs(lat), lat < 0 ? 'S' : 'N', fabs(lon), lon < 0 ? 'W' : 'E', ap);
            lv_label_set_text(s_wxLoc, loc);
        }
    }
#endif
}

// Registered once, on the whole weather panel (see ui_create) -- the mode pill and the
// image are deliberately non-clickable so every tap funnels here. The debounce swallows
// repeats from a held press, and a duplicate should another target ever be added back.
static void weather_mode_cb(lv_event_t *) {
    static uint32_t last = 0;
    const uint32_t now = lv_tick_get();
    if (now - last < 250) return;
    last = now;
    s_weatherMode = (WeatherViewMode)(((int)s_weatherMode + 1) % 3);
    build_weather();
}

// The knob changes the weather mode while the weather page is the tile on screen and not mid-swipe.
bool ui_weather_active(void) {
    return s_tv && s_tileWeather && lv_tileview_get_tile_act(s_tv) == s_tileWeather && !lv_obj_is_scrolling(s_tv);
}

// Step the mode by `steps` (+ = forward: radar, clouds, forecast, then round again; - = back). The caller
// passes the net clicks of one loop pass, so a fast spin rebuilds the page once, not once per click.
bool ui_weather_cycle(int steps) {
    const int count = 3;
    int m = ((int)s_weatherMode + steps) % count;
    if (m < 0) m += count;
    if (m == (int)s_weatherMode) return false;             // a full lap (or no net movement): nothing changed
    s_weatherMode = (WeatherViewMode)m;
    build_weather();
    return true;
}

void ui_set_weather_forecast(bool forecast) {
    s_weatherMode = forecast ? WEATHER_FORECAST : WEATHER_RADAR;
    build_weather();
}

// Rebuild whichever of list/stats is currently on screen (called on poll and on swipe).
static void (*s_viewChangedCb)(int) = nullptr;
void ui_set_view_changed_cb(void (*cb)(int idx)) { s_viewChangedCb = cb; }
// The knob changed the radar selection (fork-only). Hide the card now and (re)start the debounce:
// every further click restarts the KNOB_CARD_DELAY_MS wait, and the card shows only once the ring
// has been still for that long. The selected plane stays highlighted on the scope meanwhile.
static void card_hold_expired(lv_timer_t *t) {
    s_cardHold = false;
    lv_timer_pause(t);
    refresh_card();                      // shows the card for whatever is selected now (or nothing)
}
#if defined(KNOB_LOOKUP_DELAY_MS)
// The ring has been still for KNOB_LOOKUP_DELAY_MS: start the route and photo lookups for the selected
// aircraft now, so they are under way (often done) by the time the card shows after KNOB_CARD_DELAY_MS.
static void lookup_delay_expired(lv_timer_t *t) {
    lv_timer_pause(t);
    if (!s_cardHold) return;             // the card is already up: refresh_card() made the requests
    AcInfo in;
    if (!radar::selected(in)) return;
#if defined(AIRPORT_SELECT)
    if (in.kind == AC_KIND_AIRPORT) return;
#endif
    if (in.call[0] && strcmp(in.call, s_lastRouteReq) != 0) {
        snprintf(s_lastRouteReq, sizeof(s_lastRouteReq), "%s", in.call);
        route_request(in.call);
    }
    if (in.hex[0]) photo_request(in.hex);
}
#endif
void ui_knob_selection_changed(void) {
    if (!s_card) return;
    s_cardHold = true;
#if defined(KNOB_LOOKUP_DELAY_MS)
    if (!s_lookupTimer) s_lookupTimer = lv_timer_create(lookup_delay_expired, KNOB_LOOKUP_DELAY_MS, nullptr);
    else                lv_timer_resume(s_lookupTimer);
    lv_timer_reset(s_lookupTimer);       // count the delay from THIS click
#endif
    refresh_card();                      // hold is set, so this hides the card (and starts no lookups)
    if (!s_cardHoldTimer) {
        s_cardHoldTimer = lv_timer_create(card_hold_expired, KNOB_CARD_DELAY_MS, nullptr);
    } else {
        lv_timer_set_period(s_cardHoldTimer, KNOB_CARD_DELAY_MS);
        lv_timer_resume(s_cardHoldTimer);
    }
    lv_timer_reset(s_cardHoldTimer);     // count the delay from THIS click
}

#if defined(CARD_LIVE_UPDATE)
// A route or photo result has arrived (fork-only): redraw the card now rather than at the next feed
// poll, which can be ~2 s away. Only redraws while the card is on screen; refresh_card() does the rest.
static void card_live_cb(lv_timer_t *) {
    static unsigned s_rSeq = 0, s_pSeq = 0;
    const unsigned r = route_seq(), p = photo_seq();
    if (r == s_rSeq && p == s_pSeq) return;
    s_rSeq = r; s_pSeq = p;
    if (s_card && !lv_obj_has_flag(s_card, LV_OBJ_FLAG_HIDDEN)) refresh_card();
}
#endif

// ---------------------------------------------------------------- idle clock
// radar_view's scene steps. From the first one the HUD, the zoom button and the card make
// way for the dial, and a transparent layer on top takes the touch that wakes the radar, so
// that touch does not also select a plane, swipe a view or change the theme. LVGL counts the
// press as activity, which is what makes main.cpp send the clock away.
static lv_obj_t *s_clockCatcher = nullptr;

static void clock_stage_cb(int stage) {
    const bool up = stage != 0;
    if (up == s_clockUp) return;
    s_clockUp = up;
    lv_obj_t *chrome[] = { s_hudWifi, s_hudGps, s_hudCount, s_hudClock, s_hudBatt, s_hudDate, s_zoomBtn };
    for (lv_obj_t *o : chrome) {
        if (!o) continue;
        if (up) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
        else    lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
    refresh_card();                         // hides the card while the clock is up, restores it after
    if (!s_clockCatcher) return;
    if (up) lv_obj_clear_flag(s_clockCatcher, LV_OBJ_FLAG_HIDDEN);
    else if (!lv_obj_has_state(s_clockCatcher, LV_STATE_PRESSED))
        lv_obj_add_flag(s_clockCatcher, LV_OBJ_FLAG_HIDDEN);   // still pressed: hidden on release
}

static void clock_catcher_release_cb(lv_event_t *e) {
    if (!s_clockUp) lv_obj_add_flag(lv_event_get_target(e), LV_OBJ_FLAG_HIDDEN);
}

// ---------------------------------------------------------------- WiFi setup screen
// Shown instead of the radar when the device starts with no saved WiFi: it says how to set it up. It sits on the
// top layer over every page and takes all touches. It is never hidden again: saving WiFi in the portal restarts the
// device (see main.cpp's save callback), which then starts on the radar.
static lv_obj_t *s_setupScr = nullptr;

#ifndef SETUP_TEXT_W                // the width the setup screen's text wraps at (board headers may set it)
#define SETUP_TEXT_W 280
#endif
#ifndef SETUP_TITLE_Y               // offsets from the middle of the screen
#define SETUP_TITLE_Y -118
#endif
#ifndef SETUP_BODY_Y
#define SETUP_BODY_Y 10
#endif

static lv_obj_t *setup_label(lv_obj_t *parent, const char *text, const lv_font_t *font, lv_color_t col) {
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, SETUP_TEXT_W);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, col, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_recolor(l, true);             // "#rrggbb text#" picks out the network name and the address
    lv_label_set_text(l, text);
    return l;
}

void ui_show_wifi_setup(const char *apName, const char *url) {
    if (s_setupScr) return;
    s_setupScr = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_setupScr);
    lv_obj_set_size(s_setupScr, SCREEN_W, SCREEN_H);
    lv_obj_center(s_setupScr);
    lv_obj_set_style_bg_color(s_setupScr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_setupScr, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_setupScr, LV_OBJ_FLAG_CLICKABLE);   // takes every touch: nothing under it can be swiped or tapped
    lv_obj_clear_flag(s_setupScr, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_SCROLL_CHAIN);

    lv_obj_t *t = setup_label(s_setupScr, "WIFI SETUP", &lv_font_montserrat_20, UI_GREEN);
    lv_obj_align(t, LV_ALIGN_CENTER, 0, SETUP_TITLE_Y);

    char body[256];
    snprintf(body, sizeof(body),
             "This device needs WiFi.\n\n"
             "1. On your phone, join\n#1dff86 %s#\n\n"
             "2. If no page opens, go to\n#1dff86 %s#\n\n"
             "3. Pick your network\nand enter its password",
             apName, url);
    lv_obj_t *b = setup_label(s_setupScr, body, F14(), UI_INK);
    lv_obj_align(b, LV_ALIGN_CENTER, 0, SETUP_BODY_Y);
}

bool ui_wifi_setup_shown(void) { return s_setupScr != nullptr; }

// ---------------------------------------------------------------- full-screen photo
// Tap the aircraft photo above the card to see it full screen (boards that define PHOTO_FULLSCREEN). It is
// the large copy photo_client fetched (PH_FULL_W x PH_FULL_H at most), centred, with its corners inside the round
// glass. A tap anywhere, a knob click or a change of selection closes it.
#if defined(PHOTO_FULLSCREEN)
static lv_obj_t    *s_pfScr = nullptr, *s_pfImg = nullptr, *s_pfCredit = nullptr;
static lv_img_dsc_t s_pfDsc = {};

bool ui_photo_full_shown(void) { return s_pfScr && !lv_obj_has_flag(s_pfScr, LV_OBJ_FLAG_HIDDEN); }

void ui_photo_full_close(void) {
    if (!ui_photo_full_shown()) return;
    lv_obj_add_flag(s_pfScr, LV_OBJ_FLAG_HIDDEN);
    s_pfHex[0] = 0;
}

static void photo_full_build(void) {
    s_pfScr = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_pfScr);
    lv_obj_set_size(s_pfScr, SCREEN_W, SCREEN_H);
    lv_obj_center(s_pfScr);
    lv_obj_set_style_bg_color(s_pfScr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_pfScr, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_pfScr, LV_OBJ_FLAG_CLICKABLE);           // a tap anywhere closes it; nothing under it is touched
    lv_obj_clear_flag(s_pfScr, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_add_event_cb(s_pfScr, [](lv_event_t *) { ui_photo_full_close(); }, LV_EVENT_CLICKED, nullptr);

    s_pfImg = lv_img_create(s_pfScr);
    lv_obj_set_style_radius(s_pfImg, 6, 0);
    lv_obj_set_style_clip_corner(s_pfImg, true, 0);
    lv_obj_set_style_border_color(s_pfImg, UI_GREEN, 0);
    lv_obj_set_style_border_opa(s_pfImg, 170, 0);
    lv_obj_set_style_border_width(s_pfImg, 1, 0);
    lv_obj_clear_flag(s_pfImg, LV_OBJ_FLAG_CLICKABLE);         // taps go to the screen behind it, which closes

    s_pfCredit = lv_label_create(s_pfScr);
    lv_obj_set_style_text_font(s_pfCredit, F12(), 0);
    lv_obj_set_style_text_color(s_pfCredit, UI_DIM, 0);
    lv_obj_add_flag(s_pfScr, LV_OBJ_FLAG_HIDDEN);
}

static void photo_full_open(void) {
    AcInfo in;
    int fw = 0, fh = 0, mw, mh;
    if (!radar::selected(in) || !in.hex[0] || !photo_get_full(in.hex, &fw, &fh)) return;
    lv_color_t *buf = photo_full_buffer(&mw, &mh);
    if (!buf) return;
    if (!s_pfScr) photo_full_build();
    s_pfDsc.header.always_zero = 0;
    s_pfDsc.header.w  = (uint32_t)fw;
    s_pfDsc.header.h  = (uint32_t)fh;
    s_pfDsc.header.cf = LV_IMG_CF_TRUE_COLOR;
    s_pfDsc.data_size = (uint32_t)fw * fh * sizeof(lv_color_t);
    s_pfDsc.data      = (const uint8_t *)buf;
    lv_img_cache_invalidate_src(&s_pfDsc);                     // same buffer, possibly a new photo in it
    lv_img_set_src(s_pfImg, &s_pfDsc);
    lv_obj_center(s_pfImg);                                    // centred: its corners are closest to the glass edge
    char pcred[40] = "";
    photo_get(in.hex, nullptr, nullptr, pcred, sizeof(pcred));
    char c[52];
    snprintf(c, sizeof(c), "Photo: %s", pcred[0] ? pcred : "planespotters.net");
    lv_label_set_text(s_pfCredit, c);
    lv_obj_align_to(s_pfCredit, s_pfImg, LV_ALIGN_OUT_BOTTOM_MID, 0, 3);
    snprintf(s_pfHex, sizeof(s_pfHex), "%s", in.hex);
    lv_obj_clear_flag(s_pfScr, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_pfScr);
}

// A tap on the card's photo opens the full-screen view (the photo takes the tap, so it does not also hide the
// card the way a tap on the radar background does). The view closes on its own CLICKED, i.e. on release, so the
// closing tap cannot fall through and reopen it.
static void photo_tap_cb(lv_event_t *) {
    photo_full_open();
}
#else
bool ui_photo_full_shown(void) { return false; }
void ui_photo_full_close(void) {}
#endif

// Sweep compositor hooks (polled by display.cpp every loop pass).
bool ui_sweep_visible(void) {
    if (s_setupScr) return false;              // the setup screen covers the radar: no sweep, no idle clock
    if (ui_photo_full_shown()) return false;   // so does the full-screen photo
    return s_tv && lv_tileview_get_tile_act(s_tv) == s_tileRadar && !lv_obj_is_scrolling(s_tv);
}

int ui_sweep_masks(int16_t out[][5], int max) {
    lv_obj_t *objs[4] = { s_card, s_photo, s_photoCredit, s_zoomBtn };   // detail card, its photo, range button
    int n = 0;
    for (lv_obj_t *o : objs) {
        if (n >= max || !o || lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) continue;
        lv_area_t a;
        lv_obj_get_coords(o, &a);
        out[n][0] = a.x1; out[n][1] = a.y1; out[n][2] = a.x2; out[n][3] = a.y2;
        out[n][4] = lv_obj_get_style_radius(o, LV_PART_MAIN);
        n++;
    }
    return n;
}

static int active_view_index(void) {
    if (!s_tv) return 0;
    lv_obj_t *act = lv_tileview_get_tile_act(s_tv);
    if (act == s_tileList)    return 1;
    if (act == s_tileStats)   return 2;
    if (act == s_tileWeather) return 3;
    return 0;
}

static void refresh_active_tile(void) {
    if (!s_tv) return;
    lv_obj_t *act = lv_tileview_get_tile_act(s_tv);
    if (act == s_tileList)  build_list();
    else if (act == s_tileStats) build_stats();
    else if (act == s_tileWeather) build_weather();
}

void ui_on_data_updated(void) {
    refresh_card();
    if (s_hudCount) {
        char cbuf[8];
        snprintf(cbuf, sizeof(cbuf), "%d", radar::countInRange());
        lv_label_set_text(s_hudCount, cbuf);
    }
    refresh_active_tile();   // only the visible tile pays the rebuild cost
}

// ------------------------------------------------------------------- building
static lv_obj_t *make_tile_title(lv_obj_t *tile, const char *txt) {
    lv_obj_t *l = lv_label_create(tile);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, F16(), 0);
    lv_obj_set_style_text_color(l, UI_GREEN, 0);
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, 22);
    return l;
}

// Diameter of the round panel behind the list/stats tiles (px). 462 suits the 466 px boards; a board
// header can override it. On a 360 px screen a 462 px panel would stand 51 px above the glass and
// put the tile titles off-screen.
#ifndef ROUND_PANEL_D
#define ROUND_PANEL_D 462
#endif

// The weather tile is positioned from its panel's TOP edge, for a 462 px panel (the 466 px boards).
// A 462 px panel centred on a 360 px screen puts the 360 px radar circle in the middle (1 px off), so
// the weather panel keeps this size on every board, whatever ROUND_PANEL_D is. (Shrinking it to
// ROUND_PANEL_D moved the whole weather page about 51 px down.)
#ifndef WEATHER_PANEL_D
#define WEATHER_PANEL_D 462
#endif
// A plain (square, unclipped, rimless) weather panel. The circular clip makes LVGL mask every pixel of the
// page on every frame, which made swiping to it laggy; on a round glass the corners and the rim of a
// 462 px panel are off-screen anyway. Default off: the bigger boards keep their circle.
#ifndef WEATHER_PANEL_PLAIN
#define WEATHER_PANEL_PLAIN false
#endif

// WX_VIEW_D (the size the weather picture is shown at) has its default near the top of this file.

// Where the "N" marker sits (panel-relative y). Default: just inside the top of the drawn circle. A board
// that puts a location line there (WEATHER_LOC_Y) moves it down clear of that line.
#ifndef WX_NORTH_Y
#define WX_NORTH_Y (58 + (WX_RADAR_SIZE - WX_VIEW_D) / 2)
#endif

// Forecast page vertical nudges (px), added to the bigger boards' positions. FC_HEAD_DY moves the big
// temperature and the condition under the title; FC_METRIC_DY moves the FEELS / HUMIDITY / WIND row so
// it keeps its gap from the condition. Defaults: no change.
#ifndef FC_HEAD_DY
#define FC_HEAD_DY 0
#endif
#ifndef FC_METRIC_DY
#define FC_METRIC_DY 0
#endif

// Product name on the Stats page, before the version. A board header can override it (the knob fork does).
#ifndef FW_NAME
#define FW_NAME "Capsule Radar"
#endif

// Stats tile layout: offsets from the panel centre (px). The defaults suit the 466 px boards; a board
// header can pull them in for a smaller round glass.
#ifndef STATS_LBL_Y
#define STATS_LBL_Y -16
#endif
#ifndef STATS_GPS_Y
#define STATS_GPS_Y 90
#endif
#ifndef STATS_NET_Y
#define STATS_NET_Y 132
#endif
#ifndef STATS_NET_W
#define STATS_NET_W 320
#endif
#ifndef STATS_VER_Y
#define STATS_VER_Y 170
#endif
#ifndef STATS_WIFI_Y            // where the WiFi bars sit on the Stats page (WIFI_BARS_ON_STATS): just above the network line
#define STATS_WIFI_Y (STATS_NET_Y - 22)
#endif
#ifndef STATS_RANGE_Y           // the range dropdown on the Stats page (RANGE_ON_STATS), under the title
#define STATS_RANGE_Y -102
#endif
#ifndef STATS_MIL_Y             // the "Military only" checkbox on the Settings page (SETTINGS_PAGE), under the dropdown
#define STATS_MIL_Y -37
#endif
#ifndef STATS_THEME_Y           // the Theme dropdown on the Settings page (SETTINGS_PAGE), under Range
#define STATS_THEME_Y -38
#endif
// How far a Settings page control's hit zone reaches beyond its box (px). The rows are 12 px apart, so two zones just
// meet: a tap near the edge of one control can never be taken by its neighbour. (14 px, as it was, would have let the
// lower control steal the bottom of the one above.)
#ifndef SELECTOR_EXT_PX
#define SELECTOR_EXT_PX 6
#endif

// A full-screen round panel that clips its content to the circle (for list/stats views).
static lv_obj_t *make_round_panel(lv_obj_t *parent, int d = ROUND_PANEL_D, bool plain = false) {
    lv_obj_t *p = lv_obj_create(parent);
    lv_obj_remove_style_all(p);
    lv_obj_set_size(p, d, d);
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, lv_color_hex(0x05100A), 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    if (!plain) {
        // The circular shape, its rim and the corner clip are what make LVGL push every pixel drawn on the
        // panel through a mask, on every frame. A "plain" panel (see WEATHER_PANEL_PLAIN) skips all three.
        lv_obj_set_style_radius(p, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_color(p, UI_GREEN, 0);
        lv_obj_set_style_border_opa(p, 50, 0);
        lv_obj_set_style_border_width(p, 2, 0);
        lv_obj_set_style_clip_corner(p, true, 0);
    }
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    return p;
}

static void build_card(void) {
    s_card = lv_obj_create(s_tileRadar);
    lv_obj_remove_style_all(s_card);
    // large text needs a taller card (three 18px data lines + the route line below them)
    lv_obj_set_size(s_card, s_bigText ? 316 : 300, s_bigText ? 148 : 118);
    lv_obj_align(s_card, LV_ALIGN_CENTER, 0, s_bigText ? 56 : 66);
    lv_obj_set_style_bg_color(s_card, UI_PANEL, 0);
    lv_obj_set_style_bg_opa(s_card, 235, 0);
    lv_obj_set_style_radius(s_card, 14, 0);
    lv_obj_set_style_border_color(s_card, UI_GREEN, 0);
    lv_obj_set_style_border_opa(s_card, 90, 0);
    lv_obj_set_style_border_width(s_card, 1, 0);
    lv_obj_set_style_pad_all(s_card, 12, 0);
    lv_obj_add_flag(s_card, LV_OBJ_FLAG_CLICKABLE);   // consume taps (don't deselect)
    lv_obj_clear_flag(s_card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_card, LV_OBJ_FLAG_HIDDEN);

    s_cardTitle = lv_label_create(s_card);
    lv_obj_set_style_text_font(s_cardTitle, F16(), 0);
    lv_obj_set_style_text_color(s_cardTitle, UI_INK, 0);
    lv_obj_align(s_cardTitle, LV_ALIGN_TOP_LEFT, 0, 0);

    s_cardL = lv_label_create(s_card);
    lv_obj_set_style_text_font(s_cardL, F14(), 0);
    lv_obj_set_style_text_color(s_cardL, UI_SOFT, 0);
    lv_obj_align(s_cardL, LV_ALIGN_TOP_LEFT, 0, s_bigText ? 30 : 26);

    s_cardR = lv_label_create(s_card);
    lv_obj_set_style_text_font(s_cardR, F14(), 0);
    lv_obj_set_style_text_color(s_cardR, UI_SOFT, 0);
    lv_obj_align(s_cardR, LV_ALIGN_TOP_LEFT, s_bigText ? 160 : 150, s_bigText ? 30 : 26);

    s_cardRoute = lv_label_create(s_card);
    lv_obj_set_style_text_font(s_cardRoute, F14(), 0);
    lv_obj_set_style_text_color(s_cardRoute, UI_GREEN, 0);
    // fill the card width and dot out long "Origin -> Destination" instead of clipping
    lv_obj_set_width(s_cardRoute, s_bigText ? 292 : 276);   // card 316/300 minus pad 12 x2
    lv_label_set_long_mode(s_cardRoute, LV_LABEL_LONG_DOT);
    lv_obj_align(s_cardRoute, LV_ALIGN_TOP_LEFT, 0, s_bigText ? 100 : 76);

    // aircraft photo + credit, floating above the card (hidden until one loads)
    s_photo = lv_canvas_create(s_tileRadar);
    lv_obj_set_style_radius(s_photo, 6, 0);
    lv_obj_set_style_clip_corner(s_photo, true, 0);
    lv_obj_set_style_border_color(s_photo, UI_GREEN, 0);
    lv_obj_set_style_border_opa(s_photo, 170, 0);
    lv_obj_set_style_border_width(s_photo, 1, 0);
    lv_obj_add_flag(s_photo, LV_OBJ_FLAG_HIDDEN);
#if defined(PHOTO_FULLSCREEN)
    lv_obj_add_flag(s_photo, LV_OBJ_FLAG_CLICKABLE);        // tap: full screen (a swipe still reaches the tileview)
    lv_obj_add_event_cb(s_photo, photo_tap_cb, LV_EVENT_CLICKED, nullptr);
#endif

    s_photoCredit = lv_label_create(s_tileRadar);
    lv_obj_set_style_text_font(s_photoCredit, F12(), 0);
    lv_obj_set_style_text_color(s_photoCredit, UI_DIM, 0);
    lv_label_set_text(s_photoCredit, "");
    lv_obj_add_flag(s_photoCredit, LV_OBJ_FLAG_HIDDEN);
}

void ui_show_view(int idx) {
    if (s_tv && idx >= 0 && idx <= 3) lv_obj_set_tile_id(s_tv, (uint32_t)idx, 0, LV_ANIM_OFF);
}

// ------------------------------------------------------------------- splash
static void splash_fade_cb(void *obj, int32_t v) { lv_obj_set_style_opa((lv_obj_t *)obj, (lv_opa_t)v, 0); }
static void splash_del_cb(lv_anim_t *a) { lv_obj_del((lv_obj_t *)a->var); }

static void splash_dismiss_cb(lv_timer_t *t) {
    lv_obj_t *cont = (lv_obj_t *)t->user_data;
    lv_timer_del(t);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, cont);
    lv_anim_set_exec_cb(&a, splash_fade_cb);
    lv_anim_set_values(&a, 255, 0);
    lv_anim_set_time(&a, 600);
    lv_anim_set_ready_cb(&a, splash_del_cb);
    lv_anim_start(&a);
}

void ui_splash_show(void) {
    lv_obj_t *cont = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(cont);
    lv_obj_set_size(cont, SCREEN_W, SCREEN_H);
    lv_obj_center(cont);
    lv_obj_set_style_bg_color(cont, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(cont, LV_OPA_COVER, 0);
    lv_obj_clear_flag(cont, LV_OBJ_FLAG_SCROLLABLE);

    // concentric rings
    const lv_coord_t dia[3] = { 210, 142, 78 };
    const lv_opa_t   op[3]  = { 90, 120, 160 };
    for (int i = 0; i < 3; ++i) {
        lv_obj_t *r = lv_obj_create(cont);
        lv_obj_remove_style_all(r);
        lv_obj_set_size(r, dia[i], dia[i]);
        lv_obj_align(r, LV_ALIGN_CENTER, 0, -8);
        lv_obj_set_style_radius(r, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_color(r, UI_GREEN, 0);
        lv_obj_set_style_border_opa(r, op[i], 0);
        lv_obj_set_style_border_width(r, 2, 0);
        lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    }
    // rotating sweep
    lv_obj_t *sweep = lv_spinner_create(cont, 1400, 55);
    lv_obj_set_size(sweep, 210, 210);
    lv_obj_align(sweep, LV_ALIGN_CENTER, 0, -8);
    lv_obj_set_style_arc_opa(sweep, 0, LV_PART_MAIN);
    lv_obj_set_style_arc_color(sweep, UI_GREEN, LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(sweep, 4, LV_PART_INDICATOR);

    lv_obj_t *title = lv_label_create(cont);
    lv_label_set_text(title, "CAPSULE RADAR");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(title, UI_GREEN, 0);
    lv_obj_align(title, LV_ALIGN_CENTER, 0, 118);

    lv_obj_t *sub = lv_label_create(cont);
    lv_label_set_text(sub, "Live ADS-B radar");
    lv_obj_set_style_text_font(sub, F14(), 0);
    lv_obj_set_style_text_color(sub, UI_SOFT, 0);
    lv_obj_align(sub, LV_ALIGN_CENTER, 0, 150);

    lv_timer_t *t = lv_timer_create(splash_dismiss_cb, 2200, cont);   // hold, then fade out
    lv_timer_set_repeat_count(t, 1);
}

// What happens when a different page becomes the active one. It runs from the tileview's tile-changed
// event, which LVGL sends for a finger drag AND when the page slide switches tiles from code
// (lv_obj_set_tile_id): the slide therefore only calls it itself if that event did not. (It used to call it
// unconditionally, so every slide built the page twice.)
static uint32_t s_arrivals = 0;                            // how many times a page has arrived (lets the slide see if LVGL's own event already ran one)
#if defined(WIFI_RESET_ON_SETTINGS) && defined(SETTINGS_PAGE) && defined(WIFI_BARS_ON_STATS)
static void wifi_reset_close(void);              // (the Settings page's Reset WiFi confirm panel, further down)
#endif

static void page_arrived(void) {
    ++s_arrivals;
#if defined(RANGE_ON_STATS)
    settings_lists_close();                      // an open dropdown list belongs to the Settings page: it must not stay up over the next one
#endif
#if defined(WIFI_RESET_ON_SETTINGS) && defined(SETTINGS_PAGE) && defined(WIFI_BARS_ON_STATS)
    wifi_reset_close();                          // likewise the Reset WiFi confirm panel
#endif
    refresh_active_tile();
#if defined(LIST_WHEEL)
    // Back on the radar after choosing an aircraft in the list: release the hold the list set, so the
    // card (with its route and photo lookups) appears now, for the aircraft that was selected there.
    if (s_listHold && lv_tileview_get_tile_act(s_tv) == s_tileRadar) {
        card_hold_cancel();
        refresh_card();
    }
#endif
    if (s_viewChangedCb) s_viewChangedCb(active_view_index());   // let main remember the last view
}

#if defined(SWIPE_SLIDE)
#ifndef SWIPE_SLIDE_MS
#define SWIPE_SLIDE_MS 280
#endif
static int  s_pendingDir = 0;      // the swipe-start handler asked for a slide that has not run yet (+1 next, -1 previous)
static bool s_slideBusy  = false;  // a slide is being prepared or run
#endif

#if defined(SWIPE_SLIDE)
// Page slide (fork-only). LVGL announces a horizontal scroll of the tileview; instead of letting it redraw
// the whole screen on every frame of the drag, take over: work out which way the swipe goes, CANCEL LVGL's
// finger tracking, and queue a slide for ui_service() to run from the main loop (never from inside this
// input callback). LVGL itself works out the swipe direction BEFORE announcing it and skips its scroll step
// if the input is reset here, so nothing moves with the finger.
static void tv_scroll_begin_cb(lv_event_t *e) {
    (void)e;
    lv_indev_t *ind = lv_indev_get_act();                  // NULL when LVGL scrolls the tileview from code
    if (!ind || s_pendingDir != 0 || s_slideBusy) return;
    if (lv_indev_get_scroll_dir(ind) != LV_DIR_HOR) return;
    if (!display::transitionReady()) return;               // rotated, or no PSRAM copy: LVGL's own drag stays in charge
    const int cur = active_view_index();
    // Which neighbours this page may scroll to: finger left = next page (LV_DIR_RIGHT), finger right = previous.
    const lv_dir_t allowed = lv_obj_get_scroll_dir(s_tv);
    const bool canNext = (allowed & LV_DIR_RIGHT) && cur < 3;
    const bool canPrev = (allowed & LV_DIR_LEFT) && cur > 0;
    int dir = 0;
    if (canNext && canPrev) {                              // list and stats: the finger's direction decides
        lv_point_t v;
        lv_indev_get_vect(ind, &v);
        dir = v.x < 0 ? +1 : -1;
    } else if (canNext) {
        dir = +1;
    } else if (canPrev) {
        dir = -1;
    }
    if (dir == 0) return;
    s_pendingDir = dir;
    lv_indev_wait_release(ind);        // swallow the rest of this gesture; lifting the finger then sends no click
    lv_indev_reset(ind, NULL);         // and skip this scroll step, so nothing moves with the finger
}

// Bring the next page up on LVGL's screen, render it ONCE in full into an offscreen picture (the panel keeps
// showing the page being left), then slide from one picture to the other with no LVGL work per frame.
static void run_page_slide(int dir) {
    const int cur = active_view_index();
    const int next = cur + dir;
    if (next < 0 || next > 3) return;
    s_slideBusy = true;
    if (display::captureBegin()) {
        const uint32_t arrivalsBefore = s_arrivals;
        lv_obj_set_tile_id(s_tv, (uint32_t)next, 0, LV_ANIM_OFF);   // LVGL's tile-changed event normally builds the page here
        if (s_arrivals == arrivalsBefore) page_arrived();  // ...but if it did not, build it now (never twice)
        lv_obj_invalidate(lv_scr_act());                   // the whole screen, so the picture is complete
        lv_refr_now(NULL);                                 // render it now; flush_cb diverts it into the picture
        display::captureEnd();
        display::slide(dir, SWIPE_SLIDE_MS);
    } else {
        const uint32_t arrivalsBefore = s_arrivals;
        lv_obj_set_tile_id(s_tv, (uint32_t)next, 0, LV_ANIM_OFF);   // no memory for a second picture: plain switch
        if (s_arrivals == arrivalsBefore) page_arrived();
    }
    s_slideBusy = false;
}
#endif

// Run a page slide that the swipe-start handler queued. Called from the main loop after display::loop().
void ui_service(void) {
#if defined(SWIPE_SLIDE)
    if (s_pendingDir == 0) return;
    const int dir = s_pendingDir;
    s_pendingDir = 0;
    run_page_slide(dir);
#endif
}

// The 4-bar WiFi signal meter (bar count = RSSI strength, colour = feed health; see ui_set_status). Sets
// s_hudWifi and s_hudBars. The parent decides where it lives: the radar's top row, or the Stats page.
static void make_wifi_bars(lv_obj_t *parent, lv_align_t align, lv_coord_t x, lv_coord_t y) {
    s_hudWifi = lv_obj_create(parent);
    lv_obj_remove_style_all(s_hudWifi);
    lv_obj_set_size(s_hudWifi, 21, 14);
    lv_obj_align(s_hudWifi, align, x, y);
    lv_obj_clear_flag(s_hudWifi, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    for (int i = 0; i < 4; ++i) {
        s_hudBars[i] = lv_obj_create(s_hudWifi);
        lv_obj_remove_style_all(s_hudBars[i]);
        lv_obj_set_size(s_hudBars[i], 3, (lv_coord_t)(4 + i * 3));   // 4, 7, 10, 13 px tall
        lv_obj_align(s_hudBars[i], LV_ALIGN_BOTTOM_LEFT, (lv_coord_t)(i * 5), 0);
        lv_obj_set_style_radius(s_hudBars[i], 1, 0);
        lv_obj_set_style_bg_color(s_hudBars[i], UI_INK, 0);
        lv_obj_set_style_bg_opa(s_hudBars[i], LV_OPA_COVER, 0);
        lv_obj_clear_flag(s_hudBars[i], LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    }
}

#if defined(RANGE_ON_STATS)
// Width of the caption column in the Settings page's dropdown rows: the widest caption, so every row's dropdown
// starts at the same x whatever its caption is (the captions sit left-aligned in that column).
static int selector_caption_w(void) {
    lv_point_t a, b;
    lv_txt_get_size(&a, "Range", F16(), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_txt_get_size(&b, "Theme", F16(), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return a.x > b.x ? a.x : b.x;
}

// The look of a Settings page dropdown and of its popup list. Range and Theme both use it, so they cannot drift apart.
static void style_selector_dropdown(lv_obj_t *dd) {
    lv_obj_set_style_text_font(dd, F16(), 0);
    lv_obj_set_style_text_color(dd, UI_GREEN, 0);
    lv_obj_set_style_bg_color(dd, UI_PANEL, 0);
    lv_obj_set_style_bg_opa(dd, 225, 0);
    lv_obj_set_style_border_color(dd, UI_GREEN, 0);
    lv_obj_set_style_border_width(dd, 1, 0);
    lv_obj_set_style_border_opa(dd, 170, 0);
    lv_obj_set_style_radius(dd, 12, 0);
    // This glass is about 8 px per mm, so a fingertip target wants 55 px or more. The text is 18 px tall: 18 + 2 x 17
    // makes the box 52 px, and the hit zone reaches SELECTOR_EXT_PX beyond it on every side.
    lv_obj_set_style_pad_ver(dd, 17, 0);
    lv_obj_set_style_pad_hor(dd, 14, 0);
    lv_obj_set_ext_click_area(dd, SELECTOR_EXT_PX);
    lv_obj_set_style_shadow_width(dd, 0, 0);

    // The popup list, in the same dark style, with roomier rows than the default so each is a decent touch target.
    lv_obj_t *list = lv_dropdown_get_list(dd);
    lv_obj_set_style_text_font(list, F16(), 0);
    lv_obj_set_style_text_color(list, UI_GREEN, 0);
    lv_obj_set_style_text_line_space(list, 20, 0);              // 18 px text + 20 = a 38 px row
    lv_obj_set_style_bg_color(list, UI_PANEL, 0);
    lv_obj_set_style_bg_opa(list, 245, 0);
    lv_obj_set_style_border_color(list, UI_GREEN, 0);
    lv_obj_set_style_border_width(list, 1, 0);
    lv_obj_set_style_border_opa(list, 200, 0);
    lv_obj_set_style_radius(list, 9, 0);
    lv_obj_set_style_shadow_width(list, 0, 0);
    // the current choice, and the row under the finger, are filled
    const lv_color_t dark = lv_color_hex(0x05100A);
    lv_obj_set_style_bg_color(list, UI_GREEN, LV_PART_SELECTED | LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(list, LV_OPA_COVER, LV_PART_SELECTED | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(list, dark, LV_PART_SELECTED | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(list, UI_GREEN, LV_PART_SELECTED | LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(list, LV_OPA_COVER, LV_PART_SELECTED | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(list, dark, LV_PART_SELECTED | LV_STATE_PRESSED);
}

// The range selector: a "Range" caption and a dropdown beside it, one line, centred under the Stats title. The
// caption is measured, so the pair is centred whatever the font's widths. The dropdown's list opens downward
// over the page. Its text and selection come from range_selector_refresh().
// A tap on the "Range" caption does what a tap on the dropdown does (opens it, or closes it if it is open), so the
// whole row is one target, not just the box.
static void range_caption_cb(lv_event_t *e) {
    (void)e;
    if (!s_rangeDd) return;
    if (lv_obj_has_state(s_rangeDd, LV_STATE_CHECKED)) lv_dropdown_close(s_rangeDd);
    else                                               lv_dropdown_open(s_rangeDd);
}

static void make_range_selector(lv_obj_t *parent) {
    static const char *kRangeLabel = "Range";
    lv_point_t ls;
    lv_txt_get_size(&ls, kRangeLabel, F16(), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    const int capW = selector_caption_w();       // the caption column, shared with the Theme row so the dropdowns line up
    const int gap = 10, ddW = 150;
    const int total = capW + gap + ddW;

    s_rangeCap = lv_label_create(parent);
    lv_obj_set_style_text_font(s_rangeCap, F16(), 0);
    lv_obj_set_style_text_color(s_rangeCap, UI_SOFT, 0);
    lv_label_set_text(s_rangeCap, kRangeLabel);
    lv_obj_align(s_rangeCap, LV_ALIGN_CENTER, (lv_coord_t)(-total / 2 + ls.x / 2), STATS_RANGE_Y);
    lv_obj_add_flag(s_rangeCap, LV_OBJ_FLAG_CLICKABLE);         // labels are not clickable by default
    lv_obj_set_ext_click_area(s_rangeCap, SELECTOR_EXT_PX);
    lv_obj_add_event_cb(s_rangeCap, range_caption_cb, LV_EVENT_CLICKED, nullptr);

    s_rangeDd = lv_dropdown_create(parent);
    lv_obj_set_width(s_rangeDd, ddW);
    lv_obj_align(s_rangeDd, LV_ALIGN_CENTER, (lv_coord_t)(-total / 2 + capW + gap + ddW / 2), STATS_RANGE_Y);
    style_selector_dropdown(s_rangeDd);
    lv_obj_add_event_cb(s_rangeDd, range_changed_cb, LV_EVENT_VALUE_CHANGED, nullptr);
#if defined(HAS_THEME_SELECTOR)
    lv_obj_add_event_cb(s_rangeDd, [](lv_event_t *) { theme_dropdown_close(); }, LV_EVENT_READY, nullptr);   // READY = its list opened: only one list at a time
#endif

    range_selector_refresh();                    // the options (in the user's unit), the selection and the shown text
}

#if defined(HAS_THEME_SELECTOR)
// ---- the Theme selector: a "Theme" caption and a dropdown under Range, built the same way ----
// Picking a theme calls radar::setTheme(), which redraws the scope and tells main to save the choice, exactly as the
// long-press does. theme_selector_refresh() keeps the shown theme in step when something else changes it.
static void theme_changed_cb(lv_event_t *e) {
    radar::setTheme((int)lv_dropdown_get_selected(lv_event_get_target(e)));
}

static void theme_caption_cb(lv_event_t *e) {   // a tap on the caption does what a tap on the dropdown does
    (void)e;
    if (!s_themeDd) return;
    if (lv_obj_has_state(s_themeDd, LV_STATE_CHECKED)) lv_dropdown_close(s_themeDd);
    else                                               lv_dropdown_open(s_themeDd);
}

static void make_theme_selector(lv_obj_t *parent) {
    static const char *kThemeLabel = "Theme";
    lv_point_t ls;
    lv_txt_get_size(&ls, kThemeLabel, F16(), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    const int capW = selector_caption_w();       // the same caption column as the Range row, so the two dropdowns line up
    const int gap = 10, ddW = 150;
    const int total = capW + gap + ddW;

    s_themeCap = lv_label_create(parent);
    lv_obj_set_style_text_font(s_themeCap, F16(), 0);
    lv_obj_set_style_text_color(s_themeCap, UI_SOFT, 0);
    lv_label_set_text(s_themeCap, kThemeLabel);
    lv_obj_align(s_themeCap, LV_ALIGN_CENTER, (lv_coord_t)(-total / 2 + ls.x / 2), STATS_THEME_Y);
    lv_obj_add_flag(s_themeCap, LV_OBJ_FLAG_CLICKABLE);         // labels are not clickable by default
    lv_obj_set_ext_click_area(s_themeCap, SELECTOR_EXT_PX);
    lv_obj_add_event_cb(s_themeCap, theme_caption_cb, LV_EVENT_CLICKED, nullptr);

    s_themeDd = lv_dropdown_create(parent);
    lv_dropdown_set_options(s_themeDd, "Phosphor\nOrb\nAmber CRT\nMilitary");   // in RadarTheme order (see the static_assert above)
    lv_obj_set_width(s_themeDd, ddW);
    lv_obj_align(s_themeDd, LV_ALIGN_CENTER, (lv_coord_t)(-total / 2 + capW + gap + ddW / 2), STATS_THEME_Y);
    style_selector_dropdown(s_themeDd);
    lv_obj_add_event_cb(s_themeDd, theme_changed_cb, LV_EVENT_VALUE_CHANGED, nullptr);
    lv_obj_add_event_cb(s_themeDd, [](lv_event_t *) { range_dropdown_close(); }, LV_EVENT_READY, nullptr);   // READY = its list opened: only one list at a time
    lv_dropdown_set_selected(s_themeDd, (uint16_t)radar::theme());
}
#endif
#endif

#if defined(SETTINGS_PAGE)
// ---- the "Military only" checkbox on the Settings page (fork-only: boards that define SETTINGS_PAGE) ----
// It is the same setting as the config page's "Military only" (main's g_milOnly, saved in flash, applied by the feed
// client from the next poll); the checkbox just reports a tap to main, and main calls ui_set_military_only() when
// the web page changes it so the two never disagree.
static lv_obj_t *s_milCheck = nullptr;
static bool      s_milShown = false;                    // the state to show: set before the page exists, or from the web page
static void   (*s_milFn)(bool) = nullptr;

void ui_set_military_cb(void (*cb)(bool on)) { s_milFn = cb; }

void ui_set_military_only(bool on) {
    s_milShown = on;
    if (!s_milCheck) return;                            // not built yet: make_military_checkbox() applies s_milShown
    if (on) lv_obj_add_state(s_milCheck, LV_STATE_CHECKED);
    else    lv_obj_clear_state(s_milCheck, LV_STATE_CHECKED);   // (neither sends a value-changed event: no echo back to main)
}

static void military_changed_cb(lv_event_t *e) {
    const bool on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    s_milShown = on;
    if (s_milFn) s_milFn(on);
}

static void make_military_checkbox(lv_obj_t *parent) {
    const lv_color_t dark = lv_color_hex(0x05100A);
    s_milCheck = lv_checkbox_create(parent);
    lv_checkbox_set_text(s_milCheck, "Military only");
    lv_obj_set_style_text_font(s_milCheck, F16(), 0);
    lv_obj_set_style_text_color(s_milCheck, UI_INK, 0);
    lv_obj_set_style_pad_column(s_milCheck, 14, 0);                          // box to text
    // The tick box is the text height (18 px) plus the padding and border all round: 18 + 2 x (16 + 2) = 54 px,
    // about 7 mm on this glass, where the stock box is about half that. The hit zone reaches SELECTOR_EXT_PX further out.
    lv_obj_set_style_pad_all(s_milCheck, 16, LV_PART_INDICATOR);
    lv_obj_set_style_radius(s_milCheck, 12, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_milCheck, UI_PANEL, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_milCheck, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_border_color(s_milCheck, UI_GREEN, LV_PART_INDICATOR);
    lv_obj_set_style_border_width(s_milCheck, 2, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_milCheck, UI_GREEN, LV_PART_INDICATOR | LV_STATE_CHECKED);   // ticked: filled green...
    lv_obj_set_style_text_color(s_milCheck, dark, LV_PART_INDICATOR | LV_STATE_CHECKED);     // ...with a dark tick
    lv_obj_set_style_text_font(s_milCheck, &lv_font_montserrat_28, LV_PART_INDICATOR);       // a bigger tick
    lv_obj_set_style_shadow_width(s_milCheck, 0, LV_PART_INDICATOR);
    lv_obj_set_ext_click_area(s_milCheck, SELECTOR_EXT_PX);
    lv_obj_align(s_milCheck, LV_ALIGN_CENTER, 0, STATS_MIL_Y);
    lv_obj_add_event_cb(s_milCheck, military_changed_cb, LV_EVENT_VALUE_CHANGED, nullptr);
    if (s_milShown) lv_obj_add_state(s_milCheck, LV_STATE_CHECKED);
}
#else
void ui_set_military_cb(void (*cb)(bool on)) { (void)cb; }
void ui_set_military_only(bool on) { (void)on; }
#endif

#if defined(WIFI_RESET_ON_SETTINGS) && defined(SETTINGS_PAGE) && defined(WIFI_BARS_ON_STATS)
// ---- "Reset WiFi" on the Settings page (fork-only: boards that define WIFI_RESET_ON_SETTINGS) ----
// A small Reset button at the end of the "Wifi strength" row opens a confirm panel over the page. Only its Reset
// button calls main, which forgets the saved network and restarts into the CapsuleRadar-Setup portal: the same
// thing as the config page's Reset WiFi, for when that page cannot be reached. Leaving the page closes the panel.
static lv_obj_t *s_wrPanel = nullptr, *s_wrMsg = nullptr, *s_wrBtns = nullptr;
static void   (*s_wifiResetFn)(void) = nullptr;
static bool      s_wifiResetting = false;              // Reset was confirmed: main is about to restart

void ui_set_wifi_reset_cb(void (*cb)(void)) { s_wifiResetFn = cb; }

static void wifi_reset_close(void) {
    if (s_wrPanel && !s_wifiResetting) lv_obj_add_flag(s_wrPanel, LV_OBJ_FLAG_HIDDEN);
}

static lv_obj_t *make_wr_button(lv_obj_t *parent, const char *text, lv_color_t col, lv_coord_t x, lv_coord_t w,
                                lv_coord_t h, lv_coord_t y, lv_event_cb_t cb) {
    lv_obj_t *b = lv_btn_create(parent);
    lv_obj_set_size(b, w, h);
    lv_obj_align(b, LV_ALIGN_CENTER, x, y);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_bg_color(b, UI_PANEL, 0);
    lv_obj_set_style_bg_opa(b, 225, 0);
    lv_obj_set_style_border_color(b, col, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, F16(), 0);
    lv_obj_set_style_text_color(l, col, 0);
    lv_obj_center(l);
    return b;
}

static void wifi_reset_open_cb(lv_event_t *) {
    if (!s_wifiResetFn || !s_wrPanel) return;
#if defined(RANGE_ON_STATS)
    settings_lists_close();
#endif
    lv_obj_clear_flag(s_wrPanel, LV_OBJ_FLAG_HIDDEN);
}

static void wifi_reset_confirm_cb(lv_event_t *) {
    if (s_wifiResetting || !s_wifiResetFn) return;
    s_wifiResetting = true;
    lv_label_set_text(s_wrMsg, "Resetting WiFi...\n\nThen join\nCapsuleRadar-Setup");
    lv_obj_add_flag(s_wrBtns, LV_OBJ_FLAG_HIDDEN);
    s_wifiResetFn();                                    // main waits a moment so this text shows, then restarts
}

// The row's Reset button, centred at `x`, `y`. `parent` is the Settings page's round panel.
static void make_wifi_reset_button(lv_obj_t *parent, lv_coord_t x, lv_coord_t y) {
    lv_obj_t *b = make_wr_button(parent, "Reset", UI_EMERG, x, WIFI_RESET_BTN_W, WIFI_RESET_BTN_H, y,
                                 wifi_reset_open_cb);
    lv_obj_set_style_text_font(lv_obj_get_child(b, 0), F14(), 0);
}

// The confirm panel: covers the whole page (and takes its taps), hidden until the button is tapped. Build it after
// every other control on the page, so it is drawn over them.
static void make_wifi_reset_panel(lv_obj_t *parent) {
    s_wrPanel = lv_obj_create(parent);
    lv_obj_remove_style_all(s_wrPanel);
    lv_obj_set_size(s_wrPanel, LV_PCT(100), LV_PCT(100));
    lv_obj_center(s_wrPanel);
    lv_obj_set_style_bg_color(s_wrPanel, lv_color_hex(0x05100A), 0);
    lv_obj_set_style_bg_opa(s_wrPanel, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_wrPanel, LV_OBJ_FLAG_CLICKABLE);         // a tap on the panel must not reach the page under it
    lv_obj_clear_flag(s_wrPanel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *t = lv_label_create(s_wrPanel);
    lv_label_set_text(t, "RESET WIFI?");
    lv_obj_set_style_text_font(t, F16(), 0);
    lv_obj_set_style_text_color(t, UI_EMERG, 0);
    lv_obj_align(t, LV_ALIGN_CENTER, 0, WIFI_RESET_TITLE_Y);

    s_wrMsg = lv_label_create(s_wrPanel);
    lv_label_set_long_mode(s_wrMsg, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_wrMsg, WIFI_RESET_MSG_W);
    lv_label_set_text(s_wrMsg, "Forgets the saved network and restarts. Then join CapsuleRadar-Setup to pick a new one.");
    lv_obj_set_style_text_font(s_wrMsg, F14(), 0);
    lv_obj_set_style_text_color(s_wrMsg, UI_INK, 0);
    lv_obj_set_style_text_align(s_wrMsg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_wrMsg, LV_ALIGN_CENTER, 0, WIFI_RESET_MSG_Y);

    s_wrBtns = lv_obj_create(s_wrPanel);                       // the two buttons, hidden together once confirmed
    lv_obj_remove_style_all(s_wrBtns);
    lv_obj_set_size(s_wrBtns, LV_PCT(100), LV_PCT(100));
    lv_obj_center(s_wrBtns);
    lv_obj_clear_flag(s_wrBtns, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    const lv_coord_t half = (WIFI_RESET_CHOICE_W + WIFI_RESET_CHOICE_GAP) / 2;
    make_wr_button(s_wrBtns, "Cancel", UI_GREEN, -half, WIFI_RESET_CHOICE_W, WIFI_RESET_CHOICE_H, WIFI_RESET_CHOICE_Y,
                   [](lv_event_t *) { wifi_reset_close(); });
    make_wr_button(s_wrBtns, "Reset", UI_EMERG, half, WIFI_RESET_CHOICE_W, WIFI_RESET_CHOICE_H, WIFI_RESET_CHOICE_Y,
                   wifi_reset_confirm_cb);

    lv_obj_add_flag(s_wrPanel, LV_OBJ_FLAG_HIDDEN);
}
#else
void ui_set_wifi_reset_cb(void (*cb)(void)) { (void)cb; }
#endif

void ui_create(void) {
    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    s_tv = lv_tileview_create(scr);
    lv_obj_set_size(s_tv, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_color(s_tv, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_tv, LV_OPA_COVER, 0);
    lv_obj_set_scrollbar_mode(s_tv, LV_SCROLLBAR_MODE_OFF);

    s_tileRadar = lv_tileview_add_tile(s_tv, 0, 0, LV_DIR_RIGHT);
    s_tileList  = lv_tileview_add_tile(s_tv, 1, 0, LV_DIR_HOR);
    s_tileStats = lv_tileview_add_tile(s_tv, 2, 0, LV_DIR_HOR);
    s_tileWeather = lv_tileview_add_tile(s_tv, 3, 0, LV_DIR_LEFT);
    // The weather panel is larger than a short round screen (see WEATHER_PANEL_D), and an oversized child
    // makes its tile scrollable: the whole page could be dragged about around. The tile must not scroll
    // itself, only chain swipes to the tileview, exactly as the radar tile does.
    lv_obj_clear_flag(s_tileWeather, LV_OBJ_FLAG_SCROLLABLE);
    // Rebuild the list/stats with the latest data the moment they slide into view
    // (between polls they'd otherwise show whatever was there when last visible).
    lv_obj_add_event_cb(s_tv, [](lv_event_t *) { page_arrived(); }, LV_EVENT_VALUE_CHANGED, nullptr);
#if defined(SWIPE_SLIDE)
    lv_obj_add_event_cb(s_tv, tv_scroll_begin_cb, LV_EVENT_SCROLL_BEGIN, nullptr);   // page slide takes over the swipe
#endif

    // --- radar tile ---
    lv_obj_clear_flag(s_tileRadar, LV_OBJ_FLAG_SCROLLABLE);
    radar::init(s_tileRadar);
    radar::setRangeLabelVisible(false);                     // the zoom button shows the range instead
    lv_obj_add_flag(s_tileRadar, LV_OBJ_FLAG_CLICKABLE);     // receive taps (planes/empty)
    lv_obj_add_event_cb(s_tileRadar, radar_clicked_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_tileRadar, radar_press_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_tileRadar, radar_pressing_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_tileRadar, radar_longpress_cb, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_add_event_cb(s_tileRadar, radar_release_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_tileRadar, radar_presslost_cb, LV_EVENT_PRESS_LOST, NULL);
    build_card();

#if defined(RANGE_ON_STATS)
    // The range is chosen on the Stats page now; the radar just shows it, as plain text where the zoom button
    // was (no frame, nothing to tap). s_zoomBtn IS this label, so the idle clock hides it with the rest of the
    // HUD and the sweep compositor keeps its rectangle clear.
    s_zoomLbl = lv_label_create(s_tileRadar);
    s_zoomBtn = s_zoomLbl;
    lv_label_set_text(s_zoomLbl, "30 km");
    lv_obj_set_style_text_font(s_zoomLbl, F14(), 0);
    lv_obj_set_style_text_color(s_zoomLbl, UI_GREEN, 0);
    lv_obj_align(s_zoomLbl, LV_ALIGN_BOTTOM_MID, 0, -45);   // centred where the button's label was
#else
    // on-screen range/zoom button (reliable single tap; bottom, above the 'S' marker)
    s_zoomBtn = lv_btn_create(s_tileRadar);
    lv_obj_set_size(s_zoomBtn, 120, 44);
    lv_obj_set_ext_click_area(s_zoomBtn, 18);   // invisibly enlarge the tap target (easier to hit)
    lv_obj_align(s_zoomBtn, LV_ALIGN_BOTTOM_MID, 0, -32);
    lv_obj_set_style_radius(s_zoomBtn, 18, 0);
    lv_obj_set_style_bg_color(s_zoomBtn, UI_PANEL, 0);
    lv_obj_set_style_bg_opa(s_zoomBtn, 225, 0);
    lv_obj_set_style_border_color(s_zoomBtn, UI_GREEN, 0);
    lv_obj_set_style_border_width(s_zoomBtn, 1, 0);
    lv_obj_set_style_border_opa(s_zoomBtn, 170, 0);
    lv_obj_clear_flag(s_zoomBtn, LV_OBJ_FLAG_SCROLL_CHAIN);  // tapping it must not swipe the tileview
    lv_obj_add_event_cb(s_zoomBtn, zoom_cb, LV_EVENT_PRESSED, NULL);  // fire on touch-down, not release
    s_zoomLbl = lv_label_create(s_zoomBtn);
    lv_label_set_text(s_zoomLbl, LV_SYMBOL_LOOP " 30 km");
    lv_obj_set_style_text_font(s_zoomLbl, F14(), 0);
    lv_obj_set_style_text_color(s_zoomLbl, UI_GREEN, 0);
    lv_obj_center(s_zoomLbl);
#endif

    // top status HUD (aircraft count / clock / ...); white reads on both themes.
#if !defined(WIFI_BARS_ON_STATS)
    // WiFi is a 4-bar signal meter: bar count = RSSI strength, colour = feed health.
    make_wifi_bars(s_tileRadar, LV_ALIGN_TOP_MID, -94, 50);
#endif

    s_hudGps = lv_label_create(s_tileRadar);     // GPS satellite icon (between WiFi bars and count)
    lv_obj_set_style_text_font(s_hudGps, F14(), 0);
    lv_obj_set_style_text_color(s_hudGps, UI_GREEN, 0);
    lv_label_set_text(s_hudGps, "");             // hidden until ui_set_gps() says GPS is on
    lv_obj_align(s_hudGps, LV_ALIGN_TOP_MID, -62, 50);

#if !defined(HUD_HIDE_COUNT)                     // (the knob board does not show the aircraft count; see its header)
    s_hudCount = lv_label_create(s_tileRadar);
    lv_obj_set_style_text_font(s_hudCount, F14(), 0);
    lv_obj_set_style_text_color(s_hudCount, UI_INK, 0);
    lv_label_set_text(s_hudCount, "0");
    lv_obj_align(s_hudCount, LV_ALIGN_TOP_MID, -34, 50);
#endif

#if !defined(HUD_HIDE_CLOCK)                     // (the knob board does not show the time here; see its header)
    s_hudClock = lv_label_create(s_tileRadar);
    lv_obj_set_style_text_font(s_hudClock, F14(), 0);
    lv_obj_set_style_text_color(s_hudClock, UI_INK, 0);
    lv_label_set_text(s_hudClock, "--:--");
    lv_obj_align(s_hudClock, LV_ALIGN_TOP_MID, 30, 50);
#endif

    s_hudBatt = lv_label_create(s_tileRadar);
    lv_obj_set_style_text_font(s_hudBatt, F14(), 0);
    lv_obj_set_style_text_color(s_hudBatt, UI_INK, 0);
    lv_label_set_text(s_hudBatt, "");
    lv_obj_align(s_hudBatt, LV_ALIGN_TOP_MID, 92, 50);

    s_hudDate = lv_label_create(s_tileRadar);
    lv_obj_set_style_text_font(s_hudDate, F12(), 0);
    lv_obj_set_style_text_color(s_hudDate, UI_INK, 0);
    lv_obj_set_style_text_opa(s_hudDate, 140, 0);
    lv_label_set_text(s_hudDate, "");
    lv_obj_align(s_hudDate, LV_ALIGN_TOP_MID, 0, 70);

    // idle clock: a transparent layer above everything takes the touch that wakes the radar
    s_clockCatcher = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_clockCatcher);
    lv_obj_set_size(s_clockCatcher, SCREEN_W, SCREEN_H);
    lv_obj_clear_flag(s_clockCatcher, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_add_flag(s_clockCatcher, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK | LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s_clockCatcher, clock_catcher_release_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_clockCatcher, clock_catcher_release_cb, LV_EVENT_PRESS_LOST, NULL);
    radar::setClockStageCb(clock_stage_cb);

    // --- list tile (circular panel, clipped to the round screen) ---
    lv_obj_t *lp = make_round_panel(s_tileList);
    make_tile_title(lp, "AIRCRAFT");
    s_list = lv_list_create(lp);
#if defined(LIST_WHEEL)
    lv_obj_set_size(s_list, AC_LIST_W, AC_LIST_H);           // sized to the round glass (board header)
    lv_obj_align(s_list, LV_ALIGN_CENTER, 0, AC_LIST_Y_OFFSET);
#else
    lv_obj_set_size(s_list, s_bigText ? 340 : 300, 372);   // wider rows so big-font distances don't clip
    lv_obj_align(s_list, LV_ALIGN_CENTER, 0, 22);
#endif
    lv_obj_set_style_bg_opa(s_list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_list, 0, 0);
    lv_obj_set_style_pad_row(s_list, 2, 0);
    // rows are plain labels: they inherit font/colour from here (see build_list)
    lv_obj_set_style_text_font(s_list, F16(), 0);
    lv_obj_set_style_text_color(s_list, UI_SOFT, 0);
    lv_obj_add_event_cb(s_list, list_press_cb, LV_EVENT_PRESSED, NULL);  // pick the plane at touch-down
    lv_obj_add_event_cb(s_list, list_tap_cb, LV_EVENT_CLICKED, NULL);   // rows aren't clickable
#if defined(LIST_WHEEL)
    {   // the wheel: padding lets the first/last row reach the middle, rows snap there, and one thin
        // outline (not per row) marks the focus row
        lv_obj_set_style_pad_ver(s_list, (AC_LIST_H - AC_ROW_H) / 2, 0);   // (view height - row height) / 2
        lv_obj_set_scroll_snap_y(s_list, LV_SCROLL_SNAP_CENTER);
        lv_obj_add_event_cb(s_list, list_scroll_cb, LV_EVENT_SCROLL, NULL);
        lv_obj_add_event_cb(s_list, list_scroll_end_cb, LV_EVENT_SCROLL_END, NULL);   // list -> radar selection sync
        lv_obj_add_event_cb(s_list, list_icons_cb, LV_EVENT_DRAW_POST, NULL);        // plane / jet / helicopter icons, drawn over the rows
        lv_obj_t *band = lv_obj_create(lp);                            // created after the list: drawn over it
        lv_obj_remove_style_all(band);
        lv_obj_set_size(band, AC_LIST_W - 4, AC_ROW_H + 4);            // the row, with a little air around it
        lv_obj_align(band, LV_ALIGN_CENTER, 0, AC_LIST_Y_OFFSET);
        lv_obj_set_style_radius(band, 10, 0);
        lv_obj_set_style_border_color(band, UI_GREEN, 0);
        lv_obj_set_style_border_width(band, 1, 0);
        lv_obj_set_style_border_opa(band, 150, 0);
        lv_obj_clear_flag(band, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);   // taps pass through to the list
    }
#endif

    // The message for a list with nothing in it (no aircraft and no airports in range, for example with the military
    // filter on and none about). It sits in the middle, inside the focus outline on a wheel board. build_list() shows
    // and hides it.
    s_listEmptyLbl = lv_label_create(lp);
    lv_label_set_text(s_listEmptyLbl, "No aircraft or airports in range");
    lv_label_set_long_mode(s_listEmptyLbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_listEmptyLbl, 270);
    lv_obj_set_style_text_font(s_listEmptyLbl, F14(), 0);
    lv_obj_set_style_text_color(s_listEmptyLbl, UI_SOFT, 0);
    lv_obj_set_style_text_align(s_listEmptyLbl, LV_TEXT_ALIGN_CENTER, 0);
#if defined(LIST_WHEEL)
    lv_obj_align(s_listEmptyLbl, LV_ALIGN_CENTER, 0, AC_LIST_Y_OFFSET);
#else
    lv_obj_align(s_listEmptyLbl, LV_ALIGN_CENTER, 0, 22);
#endif
    lv_obj_add_flag(s_listEmptyLbl, LV_OBJ_FLAG_HIDDEN);

    // --- stats tile (circular panel) ---
    lv_obj_t *sp = make_round_panel(s_tileStats);
#if defined(SETTINGS_PAGE)
    // This board's page is the SETTINGS page: no aircraft count / nearest / feed text block any more (build_stats()
    // does nothing without s_statsLbl), just the controls and the network information.
    make_tile_title(sp, "SETTINGS");
#else
    make_tile_title(sp, "STATS");
    s_statsLbl = lv_label_create(sp);
    lv_obj_set_style_text_font(s_statsLbl, F16(), 0);
    lv_obj_set_style_text_color(s_statsLbl, UI_SOFT, 0);
    lv_label_set_text(s_statsLbl, "Aircraft   0");
    lv_obj_align(s_statsLbl, LV_ALIGN_CENTER, 0, STATS_LBL_Y);
#endif

    s_statsGps = lv_label_create(sp);               // GPS status line (hidden unless GPS is on)
    lv_obj_set_style_text_font(s_statsGps, F14(), 0);
    lv_obj_set_style_text_color(s_statsGps, UI_SOFT, 0);
    lv_obj_set_style_text_align(s_statsGps, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(s_statsGps, "");
    lv_obj_align(s_statsGps, LV_ALIGN_CENTER, 0, STATS_GPS_Y);

    // footer: where to reach the configuration page (IP / hostname / setup AP)
    s_statsNet = lv_label_create(sp);
    lv_obj_set_width(s_statsNet, STATS_NET_W);
    lv_obj_set_style_text_font(s_statsNet, F14(), 0);
    lv_obj_set_style_text_color(s_statsNet, UI_GREEN, 0);
    lv_obj_set_style_text_align(s_statsNet, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(s_statsNet, "");
    lv_obj_align(s_statsNet, LV_ALIGN_CENTER, 0, STATS_NET_Y);
#if defined(WIFI_BARS_ON_STATS)
    {   // The WiFi signal meter lives here on this board (not in the radar's top row), with a label on one line:
        //     Wifi strength  [bars]
        // above the network text. The label is measured, so the pair is centred whatever the font's widths.
        static const char *kWifiLabel = "Wifi strength";
        lv_point_t ls;
        lv_txt_get_size(&ls, kWifiLabel, F14(), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        const int gap = 8, barsW = 21;                                   // barsW: make_wifi_bars' container width
#if defined(WIFI_RESET_ON_SETTINGS) && defined(SETTINGS_PAGE)
        // ... and a Reset button at the end of the row:  Wifi strength  [bars]   [Reset]
        const int total = ls.x + gap + barsW + WIFI_RESET_BTN_GAP + WIFI_RESET_BTN_W;
        make_wifi_reset_button(sp, (lv_coord_t)(total / 2 - WIFI_RESET_BTN_W / 2), STATS_WIFI_Y);
#else
        const int total = ls.x + gap + barsW;
#endif
        make_wifi_bars(sp, LV_ALIGN_CENTER, (lv_coord_t)(-total / 2 + ls.x + gap + barsW / 2), STATS_WIFI_Y);
        lv_obj_t *wl = lv_label_create(sp);
        lv_obj_set_style_text_font(wl, F14(), 0);
        lv_obj_set_style_text_color(wl, UI_SOFT, 0);
        lv_label_set_text(wl, kWifiLabel);
        lv_obj_align(wl, LV_ALIGN_CENTER, (lv_coord_t)(-total / 2 + ls.x / 2), STATS_WIFI_Y);
    }
#endif
#if defined(RANGE_ON_STATS)
    make_range_selector(sp);                     // the range dropdown, under the title
    // The open list is not part of this page, and a touch screen has no focus to lose, so a tap anywhere else
    // on the page closes it.
    lv_obj_add_flag(sp, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(sp, [](lv_event_t *) { settings_lists_close(); }, LV_EVENT_CLICKED, nullptr);
#endif
#if defined(HAS_THEME_SELECTOR)
    make_theme_selector(sp);                     // "Theme", under Range
#endif
#if defined(SETTINGS_PAGE)
    make_military_checkbox(sp);                  // "Military only", under Theme
#endif
#if defined(WIFI_RESET_ON_SETTINGS) && defined(SETTINGS_PAGE) && defined(WIFI_BARS_ON_STATS)
    make_wifi_reset_panel(sp);                   // last: the confirm panel is drawn over everything above
#endif

    // power off (hold) -- top of the Stats view, under the title
    s_offBtn = lv_btn_create(sp);
    lv_obj_set_size(s_offBtn, 210, 40);
    lv_obj_set_ext_click_area(s_offBtn, 12);
    lv_obj_align(s_offBtn, LV_ALIGN_CENTER, 0, -150);
    lv_obj_set_style_radius(s_offBtn, 18, 0);
    lv_obj_set_style_bg_color(s_offBtn, UI_PANEL, 0);
    lv_obj_set_style_bg_opa(s_offBtn, 225, 0);
    lv_obj_set_style_border_color(s_offBtn, UI_EMERG, 0);
    lv_obj_set_style_border_width(s_offBtn, 1, 0);
    lv_obj_clear_flag(s_offBtn, LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_add_event_cb(s_offBtn, poweroff_cb, LV_EVENT_ALL, NULL);
    s_offLbl = lv_label_create(s_offBtn);
    lv_label_set_text(s_offLbl, LV_SYMBOL_POWER " Hold to power off");
    lv_obj_set_style_text_font(s_offLbl, F14(), 0);
    lv_obj_set_style_text_color(s_offLbl, UI_EMERG, 0);
    lv_obj_center(s_offLbl);
    lv_obj_add_flag(s_offBtn, LV_OBJ_FLAG_HIDDEN);   // shown only when ui_set_poweroff_cb(non-null)

    // hold-progress ring round the screen edge (top layer, so it shows over the Stats tile)
    s_offRing = lv_arc_create(lv_layer_top());
    lv_obj_set_size(s_offRing, SCREEN_W, SCREEN_H);
    lv_obj_center(s_offRing);
    lv_obj_remove_style(s_offRing, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(s_offRing, LV_OBJ_FLAG_CLICKABLE);
    lv_arc_set_rotation(s_offRing, 270);              // 0 degrees = 12 o'clock
    lv_arc_set_bg_angles(s_offRing, 0, 360);
    lv_arc_set_angles(s_offRing, 0, 0);
    lv_obj_set_style_arc_opa(s_offRing, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_offRing, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_offRing, 0, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_offRing, 6, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_offRing, UI_EMERG, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(s_offRing, false, LV_PART_INDICATOR);
    lv_obj_set_style_pad_all(s_offRing, 0, 0);

#if !defined(STATS_HIDE_VERSION)                // (the knob board's Settings page has no room for it; see its header)
    lv_obj_t *ver = lv_label_create(sp);            // firmware version (so users can tell what's flashed)
    lv_obj_set_style_text_font(ver, F12(), 0);
    lv_obj_set_style_text_color(ver, UI_DIM, 0);
    lv_label_set_text(ver, FW_NAME " v" FW_VERSION);
    lv_obj_align(ver, LV_ALIGN_CENTER, 0, STATS_VER_Y);
#endif

    // --- weather tile (current conditions + next three days) ---
    lv_obj_t *wp = make_round_panel(s_tileWeather, WEATHER_PANEL_D, WEATHER_PANEL_PLAIN);   // its layout is positioned from this panel's top edge
    // The entire view cycles the weather mode: there is nothing else to touch here, and a
    // 34px pill 18px from the bottom of a ROUND panel is a genuinely hard target -- measured
    // presses aimed at it landed a few px low, outside it, and read as the button ignoring
    // you. Everything below is left non-clickable so all taps funnel here.
    //
    // CLICKED, not PRESSED: this panel scroll-chains to the tileview, so dragging across it
    // is how you swipe off the view. On PRESSED every such swipe would also cycle the mode.
    // Cancel-on-scroll is exactly what a full-screen target wants -- and the finger drift
    // that made CLICKED unreliable on a small pill no longer matters now position does not.
    lv_obj_add_flag(wp, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(wp, weather_mode_cb, LV_EVENT_CLICKED, nullptr);
    lv_obj_set_style_bg_color(wp, lv_color_black(), 0); // hide square radar-tile bounds on AMOLED
    s_weatherTitle = make_tile_title(wp, "WX RADAR");
#if defined(WEATHER_TITLE_Y)
    // The title names the mode. The weather panel stands above the glass on a short round screen, so its
    // default position is off the top; a board header puts it back on the glass.
    lv_obj_align(s_weatherTitle, LV_ALIGN_TOP_MID, 0, WEATHER_TITLE_Y);
#endif
    lv_obj_set_style_bg_color(s_weatherTitle, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_weatherTitle, 170, 0);
    lv_obj_set_style_pad_left(s_weatherTitle, 8, 0);
    lv_obj_set_style_pad_right(s_weatherTitle, 8, 0);
    lv_obj_set_style_pad_top(s_weatherTitle, 2, 0);
    lv_obj_set_style_pad_bottom(s_weatherTitle, 2, 0);
    lv_obj_set_style_radius(s_weatherTitle, 8, 0);
#if defined(WEATHER_LOC_Y)
    // Where the weather is for: the home coordinates and the nearest airport, on a line under the title
    // (the bigger boards only show a nearest-airport label above the picture). It is in neither the radar
    // nor the forecast object list in build_weather(), so it stays visible in all three modes.
    s_wxLoc = lv_label_create(wp);
    lv_obj_set_style_text_font(s_wxLoc, F12(), 0);
    lv_obj_set_style_text_color(s_wxLoc, UI_SOFT, 0);
    lv_obj_set_style_bg_color(s_wxLoc, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_wxLoc, 160, 0);
    lv_obj_set_style_pad_hor(s_wxLoc, 6, 0);
    lv_obj_set_style_radius(s_wxLoc, 6, 0);
    lv_label_set_text(s_wxLoc, "");
    lv_obj_align(s_wxLoc, LV_ALIGN_TOP_MID, 0, WEATHER_LOC_Y);
#endif
    s_weatherNow = lv_label_create(wp);
    lv_obj_set_width(s_weatherNow, 330);
    lv_obj_set_style_text_font(s_weatherNow, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_weatherNow, UI_INK, 0);
    lv_obj_set_style_text_align(s_weatherNow, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(s_weatherNow, "Forecast unavailable");
    lv_obj_align(s_weatherNow, LV_ALIGN_TOP_MID, 0, 64);

    s_weatherMeta = lv_label_create(wp);
    lv_obj_set_width(s_weatherMeta, 380);
    lv_obj_set_style_text_font(s_weatherMeta, F14(), 0);
    lv_obj_set_style_text_color(s_weatherMeta, UI_SOFT, 0);
    lv_obj_set_style_text_align(s_weatherMeta, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(s_weatherMeta, "Waiting for WiFi data...");
    lv_obj_align(s_weatherMeta, LV_ALIGN_TOP_MID, 0, 150);

    s_weatherDays = lv_label_create(wp);
    lv_obj_set_width(s_weatherDays, 390);
    lv_obj_set_style_text_font(s_weatherDays, F16(), 0);
    lv_obj_set_style_text_color(s_weatherDays, UI_GREEN, 0);
    lv_obj_set_style_text_align(s_weatherDays, LV_TEXT_ALIGN_LEFT, 0);
    lv_label_set_text(s_weatherDays, "");
    lv_obj_align(s_weatherDays, LV_ALIGN_TOP_LEFT, 42, 234);
    // Legacy formatted labels are retained only to avoid touching older data-update
    // plumbing; the redesigned forecast uses independent aligned objects below.
    lv_obj_add_flag(s_weatherNow, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_weatherMeta, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_weatherDays, LV_OBJ_FLAG_HIDDEN);

    // Default mode: genuine precipitation radar with aviation-style overlays.
    s_wxAirport = lv_label_create(wp);
    lv_obj_set_style_text_font(s_wxAirport, F14(), 0);
    lv_obj_set_style_text_color(s_wxAirport, UI_SOFT, 0);
    lv_obj_set_style_bg_color(s_wxAirport, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_wxAirport, 160, 0);
    lv_obj_set_style_pad_left(s_wxAirport, 6, 0);
    lv_obj_set_style_pad_right(s_wxAirport, 6, 0);
    lv_obj_set_style_radius(s_wxAirport, 6, 0);
    lv_label_set_text(s_wxAirport, "RADAR CENTRE");
    lv_obj_align(s_wxAirport, LV_ALIGN_TOP_MID, 0, 46);

    s_wxCanvas = lv_canvas_create(wp);
#if WX_VIEW_D != WX_RADAR_SIZE
    // The picture is shown smaller than it is decoded, so it has a margin on a round glass (see
    // WX_VIEW_D). It is scaled ONCE, into its own WX_VIEW_D buffer, when a new picture arrives (see
    // wx_prescale() in build_weather): the canvas then holds a picture of exactly its own size and every
    // frame is a plain copy. (This used to be LVGL's image zoom, a per-pixel transform redone on every
    // frame of a swipe, which made swiping to this page laggy.)
    lv_obj_set_size(s_wxCanvas, WX_VIEW_D, WX_VIEW_D);
    lv_obj_align(s_wxCanvas, LV_ALIGN_TOP_MID, 0, 52 + (WX_RADAR_SIZE - WX_VIEW_D) / 2);   // centred where the 360 px one was
#else
    lv_obj_set_size(s_wxCanvas, WX_RADAR_SIZE, WX_RADAR_SIZE);
    lv_obj_align(s_wxCanvas, LV_ALIGN_TOP_MID, 0, 52);
#endif
    // Not clickable: taps pass through to the panel, which owns the whole view.
    lv_obj_clear_flag(s_wxCanvas, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_wxCanvas, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_background(s_wxCanvas);

    s_wxStatus = lv_label_create(wp);
    lv_obj_set_style_text_font(s_wxStatus, F14(), 0);
    lv_obj_set_style_text_color(s_wxStatus, UI_DIM, 0);
    lv_label_set_text(s_wxStatus, "ACQUIRING WX RADAR...");
    lv_obj_align(s_wxStatus, LV_ALIGN_TOP_MID, 0, 222);

    const int ringSize[3] = { WX_VIEW_D, WX_VIEW_D * 2 / 3, WX_VIEW_D / 3 };   // 100% / 66% / 33% of the drawn circle
    for (int i = 0; i < 3; ++i) {
        s_wxRings[i] = lv_obj_create(wp);
        lv_obj_remove_style_all(s_wxRings[i]);
        lv_obj_set_size(s_wxRings[i], ringSize[i], ringSize[i]);
        lv_obj_align(s_wxRings[i], LV_ALIGN_TOP_MID, 0, 52 + (WX_RADAR_SIZE - ringSize[i]) / 2);   // concentric with the canvas
        lv_obj_set_style_radius(s_wxRings[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_color(s_wxRings[i], UI_GREEN, 0);
        lv_obj_set_style_border_opa(s_wxRings[i], i == 0 ? 180 : 90, 0);
        lv_obj_set_style_border_width(s_wxRings[i], 1, 0);
        lv_obj_clear_flag(s_wxRings[i], LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    }
    s_wxNorth = lv_label_create(wp);
    lv_obj_set_style_text_font(s_wxNorth, F12(), 0);
    lv_obj_set_style_text_color(s_wxNorth, UI_GREEN, 0);
    lv_label_set_text(s_wxNorth, "N");
    lv_obj_align(s_wxNorth, LV_ALIGN_TOP_MID, 0, WX_NORTH_Y);
    s_wxCenter = lv_label_create(wp);
    lv_obj_set_style_text_font(s_wxCenter, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_wxCenter, UI_INK, 0);
    lv_label_set_text(s_wxCenter, "+");
    lv_obj_align(s_wxCenter, LV_ALIGN_TOP_MID, 0, 219);
    s_wxRange = lv_label_create(wp);
    lv_obj_set_style_text_font(s_wxRange, F12(), 0);
    lv_obj_set_style_text_color(s_wxRange, UI_GREEN, 0);
    lv_label_set_text(s_wxRange, "75 KM");
#if defined(WX_RANGE_ON_OUTER_RING)
    // The label is the range of the OUTER ring (the radius of the picture), so it sits on the outer ring, on
    // the right where the glass is widest, with a background so the ring line does not strike through it.
    lv_obj_set_style_bg_color(s_wxRange, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_wxRange, 200, 0);
    lv_obj_set_style_pad_hor(s_wxRange, 3, 0);
    lv_obj_set_style_radius(s_wxRange, 4, 0);
    // At most 154 px right of centre: the label is about 40 px wide, and a bigger picture's ring is so close to the
    // glass edge (360 px) that a label centred ON it would run off the screen.
    lv_obj_align(s_wxRange, LV_ALIGN_TOP_MID, LV_MIN(WX_VIEW_D / 2, 154), 225);
#else
    lv_obj_align(s_wxRange, LV_ALIGN_TOP_MID, 128 * WX_VIEW_D / WX_RADAR_SIZE, 225);   // the bigger boards: near the middle ring
#endif

    s_wxFooter = lv_label_create(wp);
    lv_obj_set_width(s_wxFooter, 360);
    lv_obj_set_style_text_font(s_wxFooter, F16(), 0);
    lv_obj_set_style_text_color(s_wxFooter, UI_INK, 0);
    lv_obj_set_style_text_align(s_wxFooter, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(s_wxFooter, "WEATHER DATA PENDING");
    lv_obj_align(s_wxFooter, LV_ALIGN_TOP_MID, 0, 326);
    lv_obj_set_style_bg_color(s_wxFooter, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_wxFooter, 185, 0);
    lv_obj_set_style_pad_hor(s_wxFooter, 8, 0);
    lv_obj_set_style_radius(s_wxFooter, 7, 0);
    s_wxMeta = lv_label_create(wp);
    lv_obj_set_width(s_wxMeta, 360);
    lv_obj_set_style_text_font(s_wxMeta, F14(), 0);
    lv_obj_set_style_text_color(s_wxMeta, UI_SOFT, 0);
    lv_obj_set_style_text_align(s_wxMeta, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(s_wxMeta, "");
    lv_obj_align(s_wxMeta, LV_ALIGN_TOP_MID, 0, 351);
    lv_obj_set_style_bg_color(s_wxMeta, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_wxMeta, 185, 0);
    lv_obj_set_style_pad_hor(s_wxMeta, 8, 0);
    lv_obj_set_style_radius(s_wxMeta, 7, 0);
    s_wxAttrib = lv_label_create(wp);
    lv_obj_set_style_text_font(s_wxAttrib, F12(), 0);
    lv_obj_set_style_text_color(s_wxAttrib, UI_DIM, 0);
    lv_label_set_text(s_wxAttrib, "WAITING FOR RADAR DATA");
    lv_obj_align(s_wxAttrib, LV_ALIGN_TOP_MID, 0, 376);
    lv_obj_set_style_bg_color(s_wxAttrib, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_wxAttrib, 170, 0);
    lv_obj_set_style_pad_hor(s_wxAttrib, 6, 0);
    lv_obj_set_style_radius(s_wxAttrib, 6, 0);

    // Forecast mode: independent, aligned objects instead of a tiny text table.
    s_fcCurrent = lv_label_create(wp);
    lv_obj_set_style_text_font(s_fcCurrent, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_fcCurrent, UI_INK, 0);
    lv_label_set_text(s_fcCurrent, "-- C");
    lv_obj_align(s_fcCurrent, LV_ALIGN_TOP_MID, 0, 68 + FC_HEAD_DY);
    s_fcCondition = lv_label_create(wp);
    lv_obj_set_style_text_font(s_fcCondition, F16(), 0);
    lv_obj_set_style_text_color(s_fcCondition, UI_SOFT, 0);
    lv_label_set_text(s_fcCondition, "Waiting for data");
    lv_obj_align(s_fcCondition, LV_ALIGN_TOP_MID, 0, 105 + FC_HEAD_DY);

    const char *metricNames[3] = { "FEELS", "HUMIDITY", "WIND" };
    const int colX[3] = { -122, 0, 122 };
    for (int i = 0; i < 3; ++i) {
        s_fcMetricName[i] = lv_label_create(wp);
        lv_obj_set_style_text_font(s_fcMetricName[i], F12(), 0);
        lv_obj_set_style_text_color(s_fcMetricName[i], UI_DIM, 0);
        lv_label_set_text(s_fcMetricName[i], metricNames[i]);
        lv_obj_align(s_fcMetricName[i], LV_ALIGN_TOP_MID, colX[i], 150 + FC_METRIC_DY);
        s_fcMetricValue[i] = lv_label_create(wp);
        lv_obj_set_style_text_font(s_fcMetricValue[i], F16(), 0);
        lv_obj_set_style_text_color(s_fcMetricValue[i], UI_INK, 0);
        lv_label_set_text(s_fcMetricValue[i], "-");
        lv_obj_align(s_fcMetricValue[i], LV_ALIGN_TOP_MID, colX[i], 170 + FC_METRIC_DY);

        s_fcDay[i] = lv_label_create(wp);
        lv_obj_set_style_text_font(s_fcDay[i], F16(), 0);
        lv_obj_set_style_text_color(s_fcDay[i], UI_GREEN, 0);
        lv_label_set_text(s_fcDay[i], "---");
        lv_obj_align(s_fcDay[i], LV_ALIGN_TOP_MID, colX[i], 226);
        s_fcDayCondition[i] = lv_label_create(wp);
        lv_obj_set_width(s_fcDayCondition[i], 116);
        lv_obj_set_style_text_font(s_fcDayCondition[i], F12(), 0);
        lv_obj_set_style_text_color(s_fcDayCondition[i], UI_SOFT, 0);
        lv_obj_set_style_text_align(s_fcDayCondition[i], LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(s_fcDayCondition[i], LV_LABEL_LONG_WRAP);
        lv_label_set_text(s_fcDayCondition[i], "");
        lv_obj_align(s_fcDayCondition[i], LV_ALIGN_TOP_MID, colX[i], 254);
        s_fcDayTemp[i] = lv_label_create(wp);
        lv_obj_set_style_text_font(s_fcDayTemp[i], F14(), 0);
        lv_obj_set_style_text_color(s_fcDayTemp[i], UI_INK, 0);
        lv_label_set_text(s_fcDayTemp[i], "");
        lv_obj_align(s_fcDayTemp[i], LV_ALIGN_TOP_MID, colX[i], 292);
        s_fcDayRain[i] = lv_label_create(wp);
        lv_obj_set_style_text_font(s_fcDayRain[i], F12(), 0);
        lv_obj_set_style_text_color(s_fcDayRain[i], lv_color_hex(0x4DDCFF), 0);
        lv_label_set_text(s_fcDayRain[i], "");
        lv_obj_align(s_fcDayRain[i], LV_ALIGN_TOP_MID, colX[i], 320);
    }
    s_fcUpdated = lv_label_create(wp);
    lv_obj_set_style_text_font(s_fcUpdated, F12(), 0);
    lv_obj_set_style_text_color(s_fcUpdated, UI_DIM, 0);
    lv_label_set_text(s_fcUpdated, "");
    lv_obj_align(s_fcUpdated, LV_ALIGN_TOP_MID, 0, 365);

    s_weatherModeBtn = lv_btn_create(wp);
    lv_obj_set_size(s_weatherModeBtn, 164, 34);
    lv_obj_align(s_weatherModeBtn, LV_ALIGN_BOTTOM_MID, 0, -18);
    lv_obj_set_style_radius(s_weatherModeBtn, 17, 0);
    lv_obj_set_style_bg_color(s_weatherModeBtn, UI_PANEL, 0);
    lv_obj_set_style_border_color(s_weatherModeBtn, UI_GREEN, 0);
    lv_obj_set_style_border_width(s_weatherModeBtn, 1, 0);
    lv_obj_clear_flag(s_weatherModeBtn, LV_OBJ_FLAG_SCROLL_CHAIN);
    // Purely a label showing which mode comes next -- the panel handles the tap, so this
    // must NOT be clickable or it would swallow presses that land on it.
    lv_obj_clear_flag(s_weatherModeBtn, LV_OBJ_FLAG_CLICKABLE);
    s_weatherModeLbl = lv_label_create(s_weatherModeBtn);
    lv_obj_set_style_text_font(s_weatherModeLbl, F12(), 0);
    lv_obj_set_style_text_color(s_weatherModeLbl, UI_GREEN, 0);
    lv_label_set_text(s_weatherModeLbl, "3-DAY FORECAST");
    lv_obj_center(s_weatherModeLbl);
#if defined(WEATHER_NO_MODE_BTN)
    // The title at the top already names the mode, and the ring (or a tap anywhere) changes it, so the
    // button at the bottom -- which only shows the NEXT mode's name -- is redundant on this board.
    lv_obj_add_flag(s_weatherModeBtn, LV_OBJ_FLAG_HIDDEN);
#endif

    lv_obj_set_tile_id(s_tv, 0, 0, LV_ANIM_OFF);
#if defined(CARD_LIVE_UPDATE)
    lv_timer_create(card_live_cb, CARD_LIVE_POLL_MS, nullptr);
#endif

    ui_splash_show();   // branded boot splash on top (auto-fades)
}
