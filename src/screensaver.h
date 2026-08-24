// ---------------------------------------------------------------------------
// screensaver.h -- the entire integration surface, four functions.
//
//   screensaver_init()            once, after the display is up
//   screensaver_tick(now_ms)      every loop; renders when it is running
//   screensaver_notify_activity() any real user input (NOT light -- see below)
//   screensaver_is_active()       true from fade-in until fade-out completes
//
// Behavioural rule from PLAN_2 sec.6: light is never an activity signal.  Only
// touch exits the screensaver.  Light feeds the hole, and the ambient channel
// drives the backlight level.
// ---------------------------------------------------------------------------
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SS_ACTIVE_UI = 0,
    SS_FADING_IN,
    SS_RUNNING,
    SS_FADING_OUT,
} screensaver_state_t;

bool screensaver_init(void);
void screensaver_tick(uint32_t now_ms);
void screensaver_notify_activity(void);
bool screensaver_is_active(void);

// Milliseconds until the screensaver arms, or 0 once it has.  The panel is
// black until then and the render loop does nothing, which on a serial log
// looks exactly like a hang -- so the HUD prints this instead of a row of
// zeros.  It also makes a noisy touch panel obvious: the countdown restarts.
uint32_t screensaver_arm_in_ms(void);
screensaver_state_t screensaver_state(void);

// True on the single tick where a touch dismissed the screensaver, so the
// application can swallow that touch instead of letting it reach the UI
// (acceptance criterion 10).
bool screensaver_consumed_touch(void);

#ifdef __cplusplus
}
#endif
