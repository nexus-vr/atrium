#pragma once

/**
 * A touchpad, touchscreen and drawing tablet for tests, as if they were plugged
 * in; does nothing outside the test bed (ZEN_TEST_IMMERSIVE):
 *
 *   mouse X Y [press|release]   moves by that, then its left button
 *   swipe FINGERS X Y           over the touchpad, in pixels
 *   pinch FINGERS SCALE
 *   finger ID down|move X Y     on the screen, 0 to 1
 *   finger ID up
 *   pen in|move|down|up|out X Y PRESSURE   all of them 0 to 1
 *   pen button 0|1
 */
void zn_made_up_device_do(const char *what);
