#pragma once

#include <stdbool.h>
#include <stdint.h>

struct zns_view;

/**
 * The frame of a window in the room: which buttons it has, what they do, and
 * its title, shown while the ray is on the frame and in the overview. Its
 * drawing and measures are in zen/view-frame.h.
 */

/** Not Atrium's own boxes, agents' panels or dialogs, nor what has just one
 * size: those neither maximize nor snap. */
bool zns_frame_can_maximize(struct zns_view *self);

/** Its buttons and title as they should be now. Called often. */
void zns_frame_update(struct zns_view *self);

/** A click on the frame's button that the ray is on. */
void zns_frame_press_button(struct zns_view *self);

/** A press on the bar: carries the window, or what Settings says for a double,
 * middle or right click on a title bar. */
void zns_frame_press_bar(struct zns_view *self, uint32_t button);

/** What Settings says for a double (BTN_LEFT), middle or right click. */
void zns_frame_click_title(struct zns_view *self, uint32_t button);

/** Super and a press on the window itself: resizes it by the corner (or edge)
 * nearest to the ray, or opens its menu. */
void zns_frame_press_content(struct zns_view *self, bool resize);
