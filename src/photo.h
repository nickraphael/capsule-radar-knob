#pragma once
// Shared aircraft-photo state (portable). The actual fetch+JPEG decode lives in
// photo_client (device-only); this just holds the decoded RGB565 image + request
// handshake, guarded for cross-thread access (like route.*).
#include <lvgl.h>
#include <stddef.h>

void photo_request(const char *hex);                 // UI: I want this hex's photo
bool photo_pending(char *hexOut, size_t n);          // network task: hex to fetch (deduped)
lv_color_t *photo_buffer(int *maxW, int *maxH);      // PSRAM RGB565 buffer to decode into
void photo_commit(int w, int h, const char *hex, const char *credit);  // ready (w=0 => none)
bool photo_get(const char *hex, int *w, int *h, char *credit, size_t cn);  // ready & matches?
bool photo_done(const char *hex);                    // fetch finished for this hex (with or without a photo)
unsigned photo_seq(void);                            // bumps on every commit (a new result to show)
// Full-screen photo (boards that define PHOTO_FULLSCREEN): a second, larger copy of the same photo. The network task
// decodes into photo_full_buffer() and passes its size to photo_commit_full(); the card's copy is shrunk from it.
lv_color_t *photo_full_buffer(int *maxW, int *maxH); // PSRAM RGB565 buffer for the large copy (nullptr without PHOTO_FULLSCREEN)
void photo_commit_full(int w, int h, int fw, int fh, const char *hex, const char *credit);  // like photo_commit, plus the large size
bool photo_get_full(const char *hex, int *w, int *h);  // the large copy is ready for this hex?
