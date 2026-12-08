#pragma once
#include "game_memory.h"
#include "web_picture.h"

namespace tempest2000 {
// Left is in cartridge coordinates. Pixels are big-endian CRY, and coverage
// distinguishes a black shadow from a transparent hole.
struct TextSurface {
    int left = 0, width = 0, height = 0;
    std::span<uint8_t> pixels, coverage;
    RasterText* texture=nullptr;
    const uint32_t* palette=nullptr;
    void put(unsigned x,unsigned y,uint16_t colour) const{
        const auto cell=size_t(y)*width+x;
        pixels[2*cell]=uint8_t(colour>>8);pixels[2*cell+1]=uint8_t(colour);
        if(!coverage.empty())coverage[cell]=1;
        if(texture){
            auto& bounds=texture->bounds;
            bounds.left=std::min(bounds.left,x);bounds.top=std::min(bounds.top,y);
            bounds.right=std::max(bounds.right,x+1);bounds.bottom=std::max(bounds.bottom,y+1);
            texture->pixels[y*texture->pitch+x]=0xff000000u|palette[colour];
        }
    }
};
void render_text(GameMemory&,GameAddress framebuffer);
void render_text_surface(GameMemory&,TextSurface);
}
