// Box art panel to the right of the menu, from libretro-thumbnails (GameTDB has no Dreamcast art).
#pragma once
#include <stdint.h>

#define COVER_PANEL_W 320
void cover_request(const char *covers_dir, const char *disc_path);   // "" path: no cover
bool cover_image(const uint32_t **px, int *w, int *h);   // the selected game's art, when it is in
const char *cover_message();                             // why there is none
const char *cover_synopsis();   // from Wikipedia, "" if none
bool cover_changed();                          // a new cover arrived since the last call
void cover_stop();                             // waits for the download thread
