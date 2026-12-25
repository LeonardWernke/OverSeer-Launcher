#pragma once
/* What runs beside the user interface: hotspot, web server, downloads. The same with and without a screen. */

/* Every 500 ms from the UI task. */
void rlp_services_tick(void);
