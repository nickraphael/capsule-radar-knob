#include "coastline.h"
#include "coastline_data.h"
#include "geo.h"
#include <vector>
#include <algorithm>
#include <math.h>
#include <string.h>

// Cached screen-space polylines for the current scope. Rebuilt only when the
// home position or range changes (a handful of times per session), so the per-
// frame render cost is zero — the chrome layer just repaints what's here.
static std::vector<std::vector<lv_point_t>> s_lines;

void coastline_project(double homeLat, double homeLon, double rangeKm,
                       float cx, float cy, float rOuterPx) {
    s_lines.clear();
    if (rangeKm <= 0) return;

    const double EDGE = 1.08;                       // include a touch past the rim, then clip
    const double rangeDeg  = rangeKm / 111.0;
    const double latMargin = rangeDeg * 1.20;
    const double cosLat    = cos(homeLat * M_PI / 180.0);
    const double lonMargin = latMargin / (cosLat < 0.15 ? 0.15 : cosLat);

    const int16_t *p = COAST_PTS;
    for (int poly = 0; poly < COAST_NUM_POLYS; ++poly) {
        const int n = COAST_POLY_LEN[poly];
        std::vector<lv_point_t> run;
        for (int i = 0; i < n; ++i) {
            const double lat = p[i * 2]     / (double)COAST_SCALE;
            const double lon = p[i * 2 + 1] / (double)COAST_SCALE;
            const double dlon = lon - homeLon;
            // cheap bounding-box reject (no trig) discards ~99% of the planet instantly;
            // the second dlon test wraps the antimeridian so e.g. home near 179E still works.
            const bool out = (fabs(lat - homeLat) > latMargin) ||
                             (fabs(dlon) > lonMargin && fabs(fabs(dlon) - 360.0) > lonMargin);
            if (!out) {
                const double dist = geo::haversineKm(homeLat, homeLon, lat, lon);
                if (dist <= rangeKm * EDGE) {
                    const double brg = geo::bearingDeg(homeLat, homeLon, lat, lon);
                    const double rPx = (dist / rangeKm) * rOuterPx;
                    const double a   = brg * M_PI / 180.0;
                    lv_point_t sp;
                    sp.x = (lv_coord_t)lroundf((float)(cx + rPx * sin(a)));
                    sp.y = (lv_coord_t)lroundf((float)(cy - rPx * cos(a)));
                    run.push_back(sp);
                    continue;
                }
            }
            if (run.size() >= 2) s_lines.push_back(std::move(run));   // flush the in-range run
            run.clear();
        }
        if (run.size() >= 2) s_lines.push_back(std::move(run));
        p += n * 2;
    }
}

void coastline_draw(lv_draw_ctx_t *ctx, lv_color_t color, lv_opa_t opa, lv_coord_t width) {
    if (s_lines.empty()) return;
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = color;
    d.width = width;
    d.opa   = opa;
    d.round_start = d.round_end = 1;   // smooth the joints on the thicker line
    for (const auto &line : s_lines) {
        for (size_t i = 1; i < line.size(); ++i) {
            lv_point_t a = line[i - 1];
            lv_point_t b = line[i];
            lv_draw_line(ctx, &d, &a, &b);
        }
    }
}

// ------------------------------------------------------------------ land and sea
// The coastline data is lines, and the lines do not run in a consistent direction, so which side is land cannot be
// read off a line. Instead:
//  1. Home is land when a line due north from it crosses the coastline an odd number of times (the North Pole is
//     sea). Every coastline in the data is part of a closed loop, so this holds anywhere, islands and seas included.
//  2. On screen, the same even-odd rule spreads that answer to every pixel: down the column through home, then
//     along each row from that column, flipping between land and sea at every coastline crossing.
// Checked against 33 known places (coasts, islands, the Caspian, both sides of the date line, Antarctica).

namespace {
struct LandSeg { float x1, y1, x2, y2; };
struct RowHit  { int16_t row; float x; };
inline float wrap180f(float d) { while (d > 180.0f) d -= 360.0f; while (d < -180.0f) d += 360.0f; return d; }
inline bool parity_le(const float *v, size_t n, float lim) {      // odd number of values <= lim (v sorted)
    return (std::upper_bound(v, v + n, lim) - v) & 1;
}
}

bool coastline_land_bits(uint8_t *bits, int w, int h, double homeLat, double homeLon, double rangeKm,
                         float cx, float cy, float rOuterPx) {
    memset(bits, 0, ((size_t)w * h + 7) / 8);
    if (rangeKm <= 0 || rOuterPx <= 0) return true;

    // Every segment that can cross the screen rectangle, with a 10% margin: the corners are hypot(w/2, h/2) px out.
    const float  reachKm  = (float)(hypot(w * 0.5, h * 0.5) / rOuterPx * rangeKm) * 1.10f;
    const float  latM     = reachKm / 111.0f;
    const float  cosLat   = (float)cos(homeLat * M_PI / 180.0);
    const float  lonM     = latM / (cosLat < 0.15f ? 0.15f : cosLat);
    const float  hLat     = (float)homeLat, hLon = (float)homeLon;
    const double kmToPx   = rOuterPx / rangeKm;

    std::vector<LandSeg> segs;
    int northHits = 0;                                    // coastline crossings due north of home
    const int16_t *p = COAST_PTS;
    for (int poly = 0; poly < COAST_NUM_POLYS; ++poly) {
        const int n = COAST_POLY_LEN[poly];
        float lat1 = p[0] / (float)COAST_SCALE, lon1 = p[1] / (float)COAST_SCALE;
        bool  have1 = false;                              // (x1, y1) projected already
        float x1 = 0, y1 = 0;
        for (int i = 1; i < n; ++i) {
            const float lat2 = p[i * 2] / (float)COAST_SCALE, lon2 = p[i * 2 + 1] / (float)COAST_SCALE;
            bool have2 = false;
            float x2 = 0, y2 = 0;
            if (fabsf(lon1 - lon2) <= 180.0f) {           // (a jump of more than 180 is the date-line seam, not a coast)
                if ((lon1 > hLon) != (lon2 > hLon)) {     // 1. the north ray
                    const float t = (hLon - lon1) / (lon2 - lon1);
                    if (lat1 + t * (lat2 - lat1) > hLat) ++northHits;
                }
                const float d1 = wrap180f(lon1 - hLon), d2 = wrap180f(lon2 - hLon);
                const bool near = !(fminf(lat1, lat2) > hLat + latM || fmaxf(lat1, lat2) < hLat - latM ||
                                    fminf(d1, d2) > lonM || fmaxf(d1, d2) < -lonM) && fabsf(d1 - d2) <= 180.0f;
                if (near) {                               // 2. a segment that can reach the screen: project it
                    auto proj = [&](float la, float lo, float &x, float &y) {
                        const double dist = geo::haversineKm(homeLat, homeLon, la, lo);
                        const double a    = geo::bearingDeg(homeLat, homeLon, la, lo) * M_PI / 180.0;
                        x = (float)(cx + dist * kmToPx * sin(a));
                        y = (float)(cy - dist * kmToPx * cos(a));
                    };
                    if (!have1) proj(lat1, lon1, x1, y1);
                    proj(lat2, lon2, x2, y2);
                    have2 = true;
                    segs.push_back({ x1, y1, x2, y2 });
                }
            }
            lat1 = lat2; lon1 = lon2; x1 = x2; y1 = y2; have1 = have2;
        }
        p += n * 2;
    }
    const bool homeLand = northHits & 1;

    // Crossings with the column through home (x = cx) and with each pixel row's centre line (y = row + 0.5).
    std::vector<float>  colY;
    std::vector<RowHit> hits;
    for (const LandSeg &s : segs) {
        if ((s.x1 > cx) != (s.x2 > cx)) colY.push_back(s.y1 + (cx - s.x1) / (s.x2 - s.x1) * (s.y2 - s.y1));
        const float lo = fminf(s.y1, s.y2), hi = fmaxf(s.y1, s.y2);
        const int r0 = std::max(0, (int)ceilf(lo - 0.5f)), r1 = std::min(h - 1, (int)floorf(hi - 0.5f));
        for (int r = r0; r <= r1; ++r) {
            const float yc = r + 0.5f;
            if ((s.y1 > yc) != (s.y2 > yc)) hits.push_back({ (int16_t)r, s.x1 + (yc - s.y1) / (s.y2 - s.y1) * (s.x2 - s.x1) });
        }
    }
    std::sort(colY.begin(), colY.end());
    std::sort(hits.begin(), hits.end(), [](const RowHit &a, const RowHit &b) {
        return a.row != b.row ? a.row < b.row : a.x < b.x;
    });

    // Land at (cx, row centre): home's answer, flipped once per column crossing between home and there.
    const bool homeColPar = parity_le(colY.data(), colY.size(), cy);
    std::vector<float> xs;
    size_t k = 0;
    for (int r = 0; r < h; ++r) {
        xs.clear();
        while (k < hits.size() && hits[k].row < r) ++k;
        while (k < hits.size() && hits[k].row == r) xs.push_back(hits[k++].x);
        const bool atCol = homeLand ^ parity_le(colY.data(), colY.size(), r + 0.5f) ^ homeColPar;
        // ...then along the row: flipped once per crossing between the column and the pixel centre.
        bool land = atCol ^ parity_le(xs.data(), xs.size(), cx);   // = the state left of every crossing
        size_t j = 0;
        const size_t base = (size_t)r * w;
        for (int x = 0; x < w; ++x) {
            const float xc = x + 0.5f;
            while (j < xs.size() && xs[j] <= xc) { land = !land; ++j; }
            if (land) bits[(base + x) >> 3] |= (uint8_t)(1u << ((base + x) & 7));
        }
    }
    return true;
}
