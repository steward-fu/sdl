// LGPL-2.1 License
// (C) 2026 Steward Fu <steward.fu@gmail.com>

#include "SDL_config.h"

#if SDL_VIDEO_DRIVER_SFOS

#ifndef __XT897_EVENT_H__
#define __XT897_EVENT_H__

#include "xt897_video.h"

void xt897_pump_events(_THIS);
void xt897_init_os_keymap(_THIS);

#endif

#endif

