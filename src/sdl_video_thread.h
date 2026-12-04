#pragma once

#include <SDL3/SDL.h>
#include <jutils.h>

// The SDL video thread may differ from a host running the frame loop. Only
// native window operations cross this boundary. They must never enter JS.
template<class Work>
bool on_sdl_video_thread(Work work) {
    if (SDL_IsMainThread()) {
        work();
        return true;
    }
    if (SDL_RunOnMainThread([](void *data) { (*static_cast<Work *>(data))(); }, &work, true))
        return true;
    error("Could not run SDL window operation: %s", SDL_GetError());
    return false;
}
