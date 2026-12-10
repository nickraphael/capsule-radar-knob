#pragma once
// World coastline background for the radar scope.
// Project the embedded Natural Earth coastline (coastline_data.h) into screen
// polylines for the current scope, then draw them under the aircraft. Projection
// is done once per home/range change (cheap bbox cull + great-circle), never per
// frame; drawing happens inside the static chrome layer's DRAW_MAIN callback.
#include <lvgl.h>

void coastline_project(double homeLat, double homeLon, double rangeKm,
                       float cx, float cy, float rOuterPx);

void coastline_draw(lv_draw_ctx_t *ctx, lv_color_t color, lv_opa_t opa, lv_coord_t width);

// Land and sea for the scope (boards with LAND_TINT). Sets bit (y * w + x) of `bits` (w * h bits, row-major,
// cleared first) when the centre of screen pixel x,y is on land, for the same projection as coastline_project().
// Runs once per home/range change, never per frame. Lakes count as land: the coastline data has no lakes.
bool coastline_land_bits(uint8_t *bits, int w, int h, double homeLat, double homeLon, double rangeKm,
                         float cx, float cy, float rOuterPx);
