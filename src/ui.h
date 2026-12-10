#pragma once
#include <stdint.h>
// M3 UI: swipeable views (radar / list / stats) + tap-to-inspect detail card.
// Pure LVGL, portable (device + SDL simulator). Builds on top of radar_view.
void ui_create(void);            // build the whole UI on the active screen
bool ui_sweep_visible(void);     // radar tile shown and not mid-swipe (sweep compositor)
int  ui_sweep_masks(int16_t out[][5], int max);   // logical x1,y1,x2,y2,radius: rounded boxes the sweep must not paint over
void ui_on_data_updated(void);   // refresh card/list/stats after radar::update()
void ui_knob_selection_changed(void); // the knob changed the radar selection: hide the detail card now, show it after KNOB_CARD_DELAY_MS of stillness
bool ui_list_active(void);       // the aircraft list is the tile on screen and not mid-swipe (the knob scrolls it then)
bool ui_list_scroll(int steps);  // knob: move the list focus by `steps` rows (+ = down); false if already at an end or not a wheel board
bool ui_weather_active(void);    // the weather page is the tile on screen and not mid-swipe (the knob changes its mode then)
bool ui_weather_cycle(int steps);// knob: step the weather mode (radar / clouds / forecast) by `steps`, wrapping; false if unchanged
void ui_show_view(int idx);      // 0 = radar, 1 = list, 2 = stats, 3 = weather
void ui_service(void);           // run a page slide the swipe handler queued (call from the main loop right after display::loop())
void ui_set_view_changed_cb(void (*cb)(int idx));  // fired on swipe — lets main remember the last view
void ui_set_status(bool wifiUp, bool feedOk, int rssi, const char *clock);  // HUD: signal bars (count=RSSI, colour: red=down, amber=stale feed, white=ok) + clock
void ui_set_battery(int pct, bool charging, bool present);  // top HUD battery indicator
void ui_set_date(const char *date);  // top HUD date line (e.g. "08 Jun 2026")
void ui_set_netinfo(const char *line);  // stats view footer: how to reach the config page
void ui_set_geo(double lat, double lon);  // the point the weather is for (home); shown on the weather page on boards that want it
void ui_set_feed_source(const char *host);  // Stats "Feed" line: which ADS-B provider served the last data
void ui_set_gps(int state, int sats, float altM);   // GPS indicator: state 0=off/hidden 1=acquiring 2=fix; HUD icon + Stats line (altM = GPS altitude, NAN if unknown)
void ui_splash_show(void);  // branded boot splash (auto-fades, covers init time)
void ui_set_range_cb(void (*cb)(float km));  // on-screen zoom button -> notify main
// The "Military only" checkbox on the Settings page (boards that define SETTINGS_PAGE; no-ops elsewhere). It is the
// same setting as the config page's: main hears of a tap through the callback, and calls ui_set_military_only()
// at boot and whenever the web page changes it, so the checkbox always shows the real state.
void ui_set_military_cb(void (*cb)(bool on));
void ui_set_military_only(bool on);
// "Reset WiFi" on the Settings page (boards that define WIFI_RESET_ON_SETTINGS; a no-op elsewhere). The callback runs
// once the user has confirmed: main forgets the saved network and restarts into the setup portal.
void ui_set_wifi_reset_cb(void (*cb)(void));
// Started with no saved WiFi: cover every page with set-up instructions (join `apName`, open `url`). Stays up until
// the device restarts, which it does once WiFi is saved in the portal.
void ui_show_wifi_setup(const char *apName, const char *url);
bool ui_wifi_setup_shown(void);
// The full-screen aircraft photo (double-tap the card's photo; boards that define PHOTO_FULLSCREEN, else no-ops).
bool ui_photo_full_shown(void);
void ui_photo_full_close(void);
void ui_set_range_km(float km);              // update the zoom button label / sync the cycle
void ui_set_units(int preset);               // 0 = Aviation (ft,kt,km) · 1 = Metric (m,km/h,km) · 2 = Imperial (ft,mph,mi)
void ui_set_large_text(bool on);             // accessibility: bigger fonts everywhere. Call BEFORE ui_create()
void ui_set_weather_forecast(bool forecast); // false = WX radar, true = 3-day forecast
void ui_set_poweroff_cb(void (*cb)(void));   // Stats view: hold the Power off button
