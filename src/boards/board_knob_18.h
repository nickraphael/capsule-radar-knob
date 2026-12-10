#pragma once
// ---------------------------------------------------------------------------
//  Board: Waveshare ESP32-S3-Knob-Touch-LCD-1.8
//  ESP32-S3R8 (8 MB OPI PSRAM, 16 MB flash), 1.8" ROUND LCD 360x360 over QSPI
//  (ST77916 family, see below), CST816D touch, rotary knob (bidirectional-switch type),
//  DRV2605L haptics, battery on an ADC divider. NO PMIC, NO IMU, NO RTC, NO GPS,
//  NO push button: the only inputs are the knob ring and the touch screen.
//
//  Every pin below comes from Waveshare's own demo (lcd_config.h / user_config.h) and was
//  exercised on the real board with bringup/main.cpp. Do not change one without
//  re-measuring (see context.txt).
// ---------------------------------------------------------------------------

#define BOARD_NAME          "ESP32-S3-Knob-Touch-LCD-1.8"
#define BOARD_PIO_ENV       "esp32-s3-knob-18"     // used in the OTA hint printed at boot

// ---------- Screen (round glass, 360x360) ----------
// The visible area is the circle inscribed in the square: radius 179 was measured fully
// visible; the four corners are NOT visible. RADAR_R_OUTER_PX is PROVISIONAL (owner to
// decide); the other boards leave 4..15 px between the outer ring and the glass edge.
#define SCREEN_W            360
#define SCREEN_H            360
#define SCREEN_CX           180
#define SCREEN_CY           180
#define RADAR_R_OUTER_PX    172

// ---------- Panel: QSPI, ST77916 family ----------
// The controller is not named by Waveshare. It is identified by comparison: the demo's init
// table matches Arduino_GFX's st77916 table in structure and in the C0-CB / D0-D2 blocks, and
// the factory firmware contains an ST77916 driver class. The init table itself is Waveshare's
// panel-tuned one, generated into boards/st77916_knob_init.h by bringup/gen_init.py (that file
// is committed; the demo it came from has no license, so see its header). Rerun that script only to regenerate it.
#define PIN_LCD_CS          14
#define PIN_LCD_SCLK        13             // QSPI PCLK
#define PIN_LCD_D0          15
#define PIN_LCD_D1          16
#define PIN_LCD_D2          17
#define PIN_LCD_D3          18
#define PIN_LCD_RST         21
#define LCD_COL_OFFSET      0              // no gap on this panel (the demo draws at 0,0)
#define LCD_ROW_OFFSET      0
// The demo clocks QSPI at 40 MHz. 80 MHz also drew static test patterns cleanly, but sustained
// full-screen LVGL redraws at 80 MHz are NOT tested yet, so start at the demo's value.
#define LCD_QSPI_HZ         40000000

// ---------- Backlight: LEDC PWM on a real GPIO (the panel has no brightness command) ----------
// Same values as the demo's lcd_bl_pwm_bsp.c: 8-bit duty, 50 kHz.
#define PIN_LCD_BL          47
#define LCD_BL_PWM_FREQ     50000
#define LCD_BL_PWM_BITS     8

// ---------- Shared I2C bus (touch + DRV2605L haptics; nothing else is fitted) ----------
#define PIN_I2C_SDA         11
#define PIN_I2C_SCL         12

// ---------- Touch: CST816D, polled ----------
#define TOUCH_DRIVER_CST816D 1
#define I2C_ADDR_TOUCH      0x15
#define PIN_TP_RST          10             // a real GPIO on this board (not an expander)
#define PIN_TP_INT          9
#define TP_MIRROR_X         false          // measured: x grows to the right, 1:1 with pixels
#define TP_MIRROR_Y         false          // measured: y grows downward, 1:1 with pixels

// ---------- Peripherals present on this board ----------
#define BOARD_HAS_PMIC      0              // no AXP2101: battery comes from an ADC pin, see below
#define BOARD_HAS_AUDIO     0              // a PCM5100A DAC exists, but nothing uses it yet

// rtc_pcf85063.cpp compiles against this address. There is no RTC on this board: its probe fails
// and the firmware falls back to NTP, as the other boards do without a stored time.
#define I2C_ADDR_RTC        0x51

// ---------- Knob (bidirectional-switch type; NOT quadrature) ----------
// Waveshare's decoder polls both lines every 3 ms; a line counts as a click when it was low for
// at least 2 consecutive samples and then rises. Line A = RIGHT (clockwise, +1), line B = LEFT
// (anticlockwise, -1). Measured: clockwise -> A, anticlockwise -> B. Internal pull-ups.
#define PIN_ENC_A           8
#define PIN_ENC_B           7

// ---------- Haptics: DRV2605L ----------
// Waveshare's setup: ERM mode, ERM open-loop, library 1, internal trigger.
#define I2C_ADDR_HAPTIC     0x5A
// Effect played on each knob click (library 1, the vendor's numbering): 1 = Strong Click 100%, the heaviest single
// click this chip's library has. It was 5 (Sharp Click 60%), which was too light. Tune by feel, strongest to lightest:
// 1 Strong Click 100%, 4 Sharp Click 100% (crisper, shorter), 2 Strong 60%, 5 Sharp 60%, 3 Strong 30%, 6 Sharp 30%;
// 7/8/9 = Soft Bump 100/60/30% are rounder and gentler. The drive voltage is left at the chip's defaults (as in
// Waveshare's demo), because the motor's rating is not known and over-driving an ERM motor can damage it.
#define HAPTIC_TICK_EFFECT  1

// While the knob is turning, the aircraft detail card stays hidden; it appears once the ring has
// been still for this long (ms). The selected plane stays highlighted on the scope meanwhile.
#define KNOB_CARD_DELAY_MS  1500
// The route and photo lookups for the knob's selection start once the ring has been still for this long (ms),
// well before the card shows. Shorter than one knob click apart would start web calls mid-spin; the requests
// only ever hold the latest aircraft, but a fetch that has started cannot be stopped.
#define KNOB_LOOKUP_DELAY_MS 400
// Redraw the detail card as soon as a route or photo result arrives, instead of at the next feed poll.
// The UI checks for a new result every CARD_LIVE_POLL_MS (ms); the check is two counter reads.
#define CARD_LIVE_UPDATE    1
#define CARD_LIVE_POLL_MS   150
// The WiFi signal bars live on the Stats page here, not in the radar's top row.
#define WIFI_BARS_ON_STATS  1
// With an aircraft selected, only ITS flight code and altitude are drawn on the scope; every other aircraft
// loses both. With nothing selected, everything is shown as before.
#define LABELS_SELECTED_ONLY 1
// Airports are bright magenta crosses that can be selected like aircraft (tap a cross, or turn the knob: they
// are stops on the same ring), with an info card (code, name, local time, distance, elevation...) and rows in
// the list with a building icon. The details come from src/airports_info.h (generated by tools/gen_airports.py;
// about 210 KB of flash). Needs "Show airports" switched on, as before.
#define AIRPORT_SELECT       1
// ...but the knob steps through the aircraft only: airports are selected by touch. With an airport selected, turning
// the knob moves on to the nearest aircraft round the dial from it. Delete this line to make airports knob stops again.
#define KNOB_AIRCRAFT_ONLY   1
// Aircraft and airports glow bright green as the radar sweep line passes over them: they come up over GLOW_RISE_MS
// as the line crosses, then fade back to their own colour over GLOW_FADE_MS. (The times are turned into degrees of
// sweep from the sweep's real speed, which on this board is one turn in 40 s: 300 ms is about 3 degrees, 3 s about
// 27.) GLOW_LEVELS is how many brightness steps there are; more is smoother, and costs a small repaint at every
// step. An aircraft squawking an emergency keeps its own colours. Needs "Show radar sweep" switched on.
#define SWEEP_GLOW           1
#define GLOW_RISE_MS         300
#define GLOW_FADE_MS         3000
#define GLOW_LEVELS          16

// ---------- Aircraft photo size ----------
// The largest photo shown (px); the image proxy resizes to it. The photo sits above the detail card
// with its bottom edge 28 px above the screen centre, so its TOP corners are the points that reach
// the glass: at 176x117 the worst-case corner is about 170 px from the centre (the glass radius is
// 180). The 466 px boards' 232x156 put that corner about 208 px out, which runs off a round 360.
// Smaller also means less to download and decode, and a smaller PSRAM buffer.
#define PH_MAXW             176
#define PH_MAXH             117
// Tap the photo to see it full screen; a tap (or a knob click) closes it. The full-screen photo is fetched at
// PH_FULL_W x PH_FULL_H and the card's copy is shrunk from it, so there is still one download per aircraft. The box
// must fit inside the round glass: a 292 x 194 box centred on the screen has its corners 175 px out (the glass is
// 180), and a photo of another shape is fitted inside that box.
#define PHOTO_FULLSCREEN    1
#define PH_FULL_W           292
#define PH_FULL_H           194

// ---------- Aircraft list: a wheel for the knob ----------
// The ring scrolls the list one row per click; the row in the middle is the focus (inside a thin
// outline), rows fade with distance from it, and a finger drag snaps to the nearest row.
// LIST_WHEEL switches this on (the other boards keep the plain list). The list box is sized for the
// round 360 glass: a row of about 210 px of text fits the glass for the rows near the middle, and the
// outer rows are faded. ROUND_PANEL_D is the round panel behind the list/stats tiles: the 466 px
// boards use 462, which on this screen would stand 51 px above the glass and put the tile titles
// ("AIRCRAFT", "STATS") off-screen.
// The AC_ prefix is deliberate: a bare LIST_H is FreeRTOS's list.h include guard, and defining it
// here silently skips that header and breaks the build.
#define LIST_WHEEL          1
#define ROUND_PANEL_D       360
#define AC_LIST_W           318     // the glass is ~340 px wide at the middle rows; the worst second line needs ~290 px of text
#define AC_LIST_H           252
#define AC_ROW_H            48      // every row is exactly TWO lines of size-14 text; a fixed height is what makes overlong text end in "..." instead of growing
#define AC_LIST_Y_OFFSET    14      // below the centre, clear of the title
// The aircraft icon spans both text lines at the right of each row (32 px, twice its design size).
// AC_ICON_PAD is the strip reserved at the row's right edge (text is centred in what is left of it);
// AC_ICON_CX is the distance from the row's right edge to the icon's centre. The icon is kept toward
// the middle of the row, not hard against the edge, so it clears the curve of the glass on the rows
// above and below the focus.
#define AC_ICON_PAD         52
#define AC_ICON_CX          34
// Icons on rows other than the outlined (selected) one are fainter: this is the strength, in percent of
// the row's own fade, that an icon reaches one row away from the middle (100 = no extra fade).
#define AC_ICON_FAINT_PCT   35

// ---------- Radar selection ----------
// Tapping the radar's background hides the aircraft card but KEEPS the selection (other boards clear it).
// Tapping the selected aircraft again brings the card back; the knob's "none" stop is how you deselect.
#define KEEP_SELECTION_ON_BG_TAP 1
// Holding a finger still on the radar does NOT cycle the theme here (the other boards' long-press). The theme is
// chosen on the Settings page or the config page, and a slow tap on an aircraft just selects it.
#define NO_HOLD_THEME       1
// The selected aircraft is marked by a small circle that pulses, so it still shows with the card hidden:
// SEL_FLASH_MS per cycle, between SEL_FLASH_MIN_OPA (out of 255) and full strength.
#define SEL_FLASH_MS        1000
#define SEL_FLASH_MIN_OPA   45

// ---------- Radar page overlay ----------
// The aircraft count and the clock, in the row just under the N, are not created on this board (the idle clock
// still works; it is a separate thing). The date under that row, and the battery percentage when running on
// battery, stay. Delete either line to bring that label back.
#define HUD_HIDE_COUNT      1
#define HUD_HIDE_CLOCK      1

// ---------- Settings page and weather tiles on the round 360 glass ----------
// The Settings page (the shared code calls it the Stats tile), top to bottom, as offsets from the middle of
// the glass (px). The title sits at -158..-140.
//   "Range" + dropdown                -128..-76    (52 px tall; its list opens downward over the page)
//   "Theme" + dropdown                 -64..-12    (52 px tall, the same look as Range)
//   "Military only" checkbox             0..54     (a 54 px tick box; the whole row is the target)
//   "Wifi strength" + bars              66..82
//   "Configure at..." (3 lines of 14)   92..140
// The version text is gone (STATS_HIDE_VERSION) to make room; it is still in the boot log.
// (This glass is about 8 px per mm, so a fingertip target wants 55 px or more; the controls are about that. Rows are
// 12 px apart and each control's hit zone reaches 6 px beyond its box, so neighbouring zones just meet and a tap near
// the edge of one is never taken by the next.)
#define STATS_RANGE_Y       -102
#define STATS_THEME_Y       -38
#define STATS_MIL_Y         27
#define STATS_WIFI_Y        74
#define STATS_NET_Y         116
#define STATS_HIDE_VERSION  1
// The range is chosen on this page (a dropdown under the title); the radar page's zoom button is gone, and it
// just shows the current range as plain text where the button was.
#define RANGE_ON_STATS      1
// This board's Stats page is its SETTINGS page: titled SETTINGS, with the aircraft count / nearest / feed text
// block gone, a Theme dropdown under Range (the same choice as the long-press and the config page), and a
// "Military only" checkbox (the same setting as the config page's) under that.
#define SETTINGS_PAGE       1
// How far (px) a finger may drift between touching a button and lifting and still count as a TAP. Past it LVGL
// takes the touch for the start of a swipe: a dropdown or checkbox then stays as it was (and the page can slide).
// LVGL's own default is 10; a fingertip on a screen this small rolls more than that. Swipes just need to be 16 px
// instead of 10 before they are recognised.
#define TOUCH_SCROLL_LIMIT  16
// "Reset WiFi" from the device itself (this board has no button, so without it the saved network can only be cleared
// from the config page, which needs that network). A small Reset button ends the "Wifi strength" row; it opens a
// confirm panel over the page, and only that panel's Reset forgets the network and restarts into CapsuleRadar-Setup.
// Delete the WIFI_RESET_ON_SETTINGS line to remove it. The row's button (px; its centre is on STATS_WIFI_Y, so a
// 30 px button spans 59..89, between the checkbox above and the network text below):
#define WIFI_RESET_ON_SETTINGS 1
#define WIFI_RESET_BTN_W    72
#define WIFI_RESET_BTN_H    30
#define WIFI_RESET_BTN_GAP  14      // from the bars to the button
// The confirm panel, as offsets from the middle of the glass: title, message (wrapped to WIFI_RESET_MSG_W), and the
// Cancel / Reset pair side by side, each a full fingertip target.
#define WIFI_RESET_TITLE_Y  -70
#define WIFI_RESET_MSG_Y    -14
#define WIFI_RESET_MSG_W    250
#define WIFI_RESET_CHOICE_Y 62
#define WIFI_RESET_CHOICE_W 110
#define WIFI_RESET_CHOICE_H 56
#define WIFI_RESET_CHOICE_GAP 20
// Land and sea on the radar in slightly different colours, one pair per theme (LAND_SEA_* in radar_view.cpp). The
// map is worked out once per centre or range change (the boot log prints how long it took) and then just copied
// on each redraw. Delete the LAND_TINT line to go back to the plain background.
#define LAND_TINT            1
// The network text under the wifi bars shows just the IP address, without the centre point's coordinates.
#define STATS_NET_NO_GEO    1
// Weather: its layout is positioned from the panel's TOP edge, for a 462 px panel. Centred on this
// glass, a 462 px panel puts the 360 px radar circle in the middle (1 px off). Do not shrink it to
// ROUND_PANEL_D: that moved the whole weather page about 51 px down.
#define WEATHER_PANEL_D     462
// The weather page's background is a plain rectangle, not the masked circle the other pages use. LVGL
// pushes every pixel drawn on a clipped circular panel through a mask on every frame, which made swiping
// to this page laggy; here nothing visible changes (the bezel hides the corners, and this panel's rim is
// off-screen).
#define WEATHER_PANEL_PLAIN true
// The title names the weather mode (WX RADAR / SAT CLOUDS / WEATHER). Panel-relative y: the 462 px panel
// stands 51 px above the glass, so 71 puts the title 20 px from the top of the glass.
#define WEATHER_TITLE_Y     71
// The title names the mode and the ring (or a tap anywhere) changes it, so the button at the bottom,
// which only shows the NEXT mode's name, is dropped on this board.
#define WEATHER_NO_MODE_BTN 1
// The "nearest airport to the radar centre" label is positioned above the picture for the bigger
// boards; on this glass it is half above the screen and shows as clipped text at the top.
#define WEATHER_NO_AIRPORT  1
// The radar / cloud picture is a 360 px crop. Shown 1:1 it would fill this 360 px glass edge to edge and look
// zoomed in, so it is scaled about its centre (with its rings and labels) to WX_VIEW_D: it shows the same area,
// smaller, with a margin of (360 - WX_VIEW_D) / 2 px round it. 320 leaves 20 px (it was 280, a 40 px gap). The
// title, the location line and the attribution are drawn on dark backings, so where a bigger picture reaches
// them they stay readable. The most it can be is 360.
#define WX_VIEW_D           320
// Forecast page: the bigger boards' layout starts the big temperature 17 px from the top of this glass,
// right where the title now sits, so the two overprinted. FC_HEAD_DY moves the temperature and the
// condition line down clear of the title; FC_METRIC_DY moves the FEELS / HUMIDITY / WIND row down to
// keep its gap from the condition. The day columns and "UPDATED" already fit and stay put.
// 47 / 25 leave room for the location line (WEATHER_LOC_Y) between the title and the temperature:
// title 20-44, location 46-60, temperature 64-96, condition 101-120, metrics 124-163, days from 175.
#define FC_HEAD_DY          47
#define FC_METRIC_DY        25
// Location line on the weather page (panel-relative y; the panel stands 51 px above the glass, so 97 is
// 46 px from the top, just under the title): "33.87S 151.21E | SYD 20 km S". The "N" marker moves down
// to sit just under it.
#define WEATHER_LOC_Y       97
#define WX_NORTH_Y          117
// The distance label ("75 KM") is the radius of the picture, i.e. the range of the OUTER ring, so it
// sits on the outer ring (right-hand side) rather than near the middle ring as on the bigger boards.
#define WX_RANGE_ON_OUTER_RING 1

// ---------- Defaults and identity (knob fork) ----------
// config.h defines these for the upstream project BEFORE this header is included, so they are
// #undef'd and redefined here (a plain #define would only warn, and the earlier value could win).
//
// The idle clock (or dim) starts after 60 s without a touch or knob turn; the shared default is 20 s.
// A value saved from the config page ("Clock or dim after") still wins over this default.
#undef  IDLE_DIM_MS
#define IDLE_DIM_MS         60000
// The board always opens on this page (0 radar, 1 list, 2 stats, 3 weather) instead of restoring the one
// last left, which is what the other boards do.
#define BOOT_VIEW           0
// A swipe between pages becomes a smooth slide of two finished pictures instead of LVGL redrawing the whole
// screen on every frame of a finger drag (about 85 ms a frame here, so about 12 fps). The page does NOT
// follow the finger: the swipe is recognised as soon as it starts and the slide then runs by itself over
// SWIPE_SLIDE_MS. Falls back to LVGL's normal drag if the display is rotated or the PSRAM picture is missing.
// Delete the SWIPE_SLIDE line to go back to the plain drag.
#define SWIPE_SLIDE         1
#define SWIPE_SLIDE_MS      280
// The weather page opens on the 3-day forecast instead of the radar.
#define WEATHER_DEFAULT_FORECAST 1
// The satellite cloud picture covers a true circle of this radius around the centre (the rain radar's is 75 km,
// so the two modes now share the same outer ring). The request is sized in kilometres, with the longitude span
// widened by 1/cos(latitude), so the picture has the same scale both ways and the rings are real circles. Without
// this the window is a fixed +-2 x +-3 degrees (about 445 x 377 km at 55 N), labelled "200 KM". Note the satellite's
// own pixels are 1 to 3 km, so a small radius shows them as visible blocks.
#define CLOUD_RADIUS_KM     75
// This fork's own name and version: the Stats page, the config page footer and the boot log.
#undef  FW_VERSION
#define FW_VERSION          "1.0.0"
#define FW_NAME             "Capsule Radar Knob"

// ---------- Battery sense ----------
// GPIO 1 (ADC1 channel 0) behind a divide-by-two divider; 12 dB attenuation;
// V = raw * 3.3 / 4096 * 2. MEASURED: about 4.7 V on USB (the USB-fed rail), 4.16 V on battery.
// It shows the battery only while USB is NOT connected.
#define PIN_BATT_SENSE      1
