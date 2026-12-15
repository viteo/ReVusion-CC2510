#ifndef ROTATE_H
#define ROTATE_H

#include "epd.h"
#include <stdint.h>

// Maps the upright content canvas (epd.h) onto the panel's native scan order.
// 0 and 180 are row-to-row (180 mirrors the row); 90 and 270 are transposes,
// served from the image store.
//
// Images and art do not come through here: they are drawn in native panel
// order (EPD_*) and streamed directly with epd_update().

// Draw a content (a row source in the upright canvas) to the panel: stream for
// 0/180, render into the image store and transpose for 90/270.
void display_rows(epd_row_fn source, uint8_t temperature_c);

#endif
