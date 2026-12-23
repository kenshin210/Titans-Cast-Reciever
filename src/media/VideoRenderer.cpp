#include "media/VideoRenderer.hpp"

#ifdef TITANS_HAVE_SDL2
#include <SDL2/SDL.h>
#endif

namespace titans::media {

VideoRenderer::~VideoRenderer() { close(); }

bool VideoRenderer::open(bool fullscreen, int displayIndex) {
#ifdef TITANS_HAVE_SDL2
    if (SDL_Init(SDL_INIT_VIDEO) < 0) return false;
    SDL_Rect bounds{};
    if (SDL_GetDisplayBounds(displayIndex, &bounds) < 0) return false;
    Uint32 flags = SDL_WINDOW_SHOWN | (fullscreen ? SDL_WINDOW_FULLSCREEN : 0);
    SDL_Window* window = SDL_CreateWindow(
        "Titans Cast", bounds.x, bounds.y, bounds.w, bounds.h, flags);
    if (!window) return false;
    SDL_Renderer* renderer = SDL_CreateRenderer(
        window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer) {
        SDL_DestroyWindow(window);
        return false;
    }
    window_ = window;
    renderer_ = renderer;
    return true;
#else
    (void)fullscreen;
    (void)displayIndex;
    return false;
#endif
}

void VideoRenderer::close() noexcept {
#ifdef TITANS_HAVE_SDL2
    if (texture_) SDL_DestroyTexture(static_cast<SDL_Texture*>(texture_));
    if (renderer_) SDL_DestroyRenderer(static_cast<SDL_Renderer*>(renderer_));
    if (window_) SDL_DestroyWindow(static_cast<SDL_Window*>(window_));
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
#endif
    texture_ = nullptr;
    renderer_ = nullptr;
    window_ = nullptr;
}

bool VideoRenderer::render(const DecodedVideoFrame& frame) {
#ifdef TITANS_HAVE_SDL2
    if (!window_ || !renderer_) return false;
    SDL_Renderer* renderer = static_cast<SDL_Renderer*>(renderer_);
    if (!texture_) {
        SDL_Texture* texture = SDL_CreateTexture(
            renderer, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING,
            frame.width, frame.height);
        if (!texture) return false;
        texture_ = texture;
    }
    SDL_Texture* texture = static_cast<SDL_Texture*>(texture_);
    if (SDL_UpdateTexture(texture, nullptr, frame.rgb24.data(),
                          frame.width * 3) < 0) return false;
    SDL_RenderClear(renderer);
    SDL_Rect destination{};
    SDL_RenderGetViewport(renderer, &destination);
    SDL_RenderCopy(renderer, texture, nullptr, &destination);
    SDL_RenderPresent(renderer);
    return true;
#else
    (void)frame;
    return false;
#endif
}

bool VideoRenderer::isOpen() const noexcept { return window_ != nullptr; }

} // namespace titans::media
