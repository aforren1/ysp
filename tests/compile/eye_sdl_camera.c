/* Compile check: ysp/eye.h's SDL3 camera glue, which a second inclusion
 * after SDL3/SDL_camera.h adds. SDL_events.h alone brings that header, so
 * the glue must include SDL_timer.h itself (v0.5.1). It converts a surface
 * of each 24- and 32-bit format and refuses one it does not take (YUY2)
 * before it feeds; it times
 * SDL's tick against ysp_rt. With no instance open the feed answers
 * YEYE_ERR_STATE. A removal event for its camera ID ends the camera (no feed
 * after it); another camera's does not. Returns 0. */
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"
#include <SDL3/SDL_events.h>   /* brings SDL_camera.h, not SDL_timer.h, which the glue needs */
#include "ysp/eye.h"   /* again, after SDL_camera.h: the glue */

#include <stdio.h>

int main(void) {
    static yeye_tracker e;
    static const SDL_PixelFormat ok_fmt[6] = { SDL_PIXELFORMAT_RGB24, SDL_PIXELFORMAT_BGR24, SDL_PIXELFORMAT_RGBA32,
                                               SDL_PIXELFORMAT_RGBX32, SDL_PIXELFORMAT_BGRA32, SDL_PIXELFORMAT_BGRX32 };
    yeye_sdl_camera c;
    int i, ok = 1;
    yeye_sdl_camera_sync(&c, NULL);
    c.id = 7;   /* as SDL_GetCameraID() of an open camera */
    ok = ok && c.width_ns >= 0 && c.width_ns < YRT_MS(5);
    for (i = 0; i < 6; i++) {
        SDL_Surface* s = SDL_CreateSurface(8, 4, ok_fmt[i]);
        ok = ok && s && yeye_sdl_camera_feed(&e, &c, s, 1000) == YEYE_ERR_STATE;
        SDL_DestroySurface(s);
    }
    {
        SDL_Surface* s = SDL_CreateSurface(8, 4, SDL_PIXELFORMAT_YUY2);
        ok = ok && s && yeye_sdl_camera_feed(&e, &c, s, 1000) == YEYE_ERR_ARG;
        SDL_DestroySurface(s);
    }
    ok = ok && yeye_sdl_camera_feed(&e, &c, NULL, 0) == YEYE_ERR_ARG;
    {
        SDL_Event ev;
        SDL_zero(ev);
        ev.type = SDL_EVENT_CAMERA_DEVICE_REMOVED;
        ev.cdevice.which = 8;
        ok = ok && !yeye_sdl_camera_event(&e, &c, &ev) && !c.gone;
        ev.cdevice.which = 7;
        ok = ok && yeye_sdl_camera_event(&e, &c, &ev) && c.gone;
        /* a zombie frame is not fed, whatever its format */
        ok = ok && yeye_sdl_camera_feed(&e, &c, NULL, 0) == YEYE_ERR_STATE;
        ev.type = SDL_EVENT_QUIT;
        ok = ok && !yeye_sdl_camera_event(&e, &c, &ev);
    }
    if (!ok) printf("eye_sdl_camera: FAIL\n");
    return ok ? 0 : 1;
}
