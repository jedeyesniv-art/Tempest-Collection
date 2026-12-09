#pragma once
#include <SDL3/SDL.h>
#include <memory>
struct ID3D11Texture2D;
class CollectionCrt {
    struct State;
    std::unique_ptr<State> state;
public:
    CollectionCrt();
    ~CollectionCrt();
    void reset();
    SDL_Texture* filter(SDL_Renderer*,SDL_Texture*,ID3D11Texture2D* lights,int mode,int columns,int rows,bool light_layer,bool layered,ID3D11Texture2D* raster_texture,ID3D11Texture2D* web_texture,ID3D11Texture2D* star_texture,bool remaster=false);
};
