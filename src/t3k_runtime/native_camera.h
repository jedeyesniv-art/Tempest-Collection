#pragma once
// Camera view (settings t3k_camera; LB in play): 0 = standard (the original framing), 1 = close (the web zoomed to fill
// the screen area, up to kMaxZoom). The renderer scales / moves the world part of the picture (t3knative::Renderer::
// SetCamera); the HUD stays put. Owner 2026-11-29: widescreen left much of the screen unused.
#include "../t3k_native.h"
#include "../settings.h"
#include "game/TempestSceneTiming.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
namespace tempest_native {
class NativeCamera {
public:
    static constexpr float kMaxZoom=1.4f;      // "around 30-40%" (owner)
    static constexpr float kWebMargin=18.f;    // game pixels around the web (the claw sits outside the near rim)
    static constexpr float kEdgeMargin=6.f;    // game pixels kept clear at the screen edges
    static constexpr float kEaseSeconds=0.35f; // time constant of the camera's moves
    static int mode(){return std::clamp(int(settings::Num("t3k_camera",0)),0,1);}
    // dst: where the 360 x 240 picture goes; area: the screen area to fill (the wide view, or dst). enabled = false (the
    // original-resolution renderer): the original view. Returns the camera for this picture.
    t3knative::Renderer::Camera update(const t3knative::Picture& picture,SceneTimingKind kind,const SDL_FRect& dst,const SDL_FRect& area,bool enabled){
        uint64_t now=SDL_GetTicksNS();
        float dt=last_?float(double(now-last_)*1e-9):1.f;last_=now;dt=std::clamp(dt,0.f,0.1f);
        const bool hold=kind==SceneTimingKind::death||kind==SceneTimingKind::pause;
        if(!hold){
            target_={};
            if(enabled&&mode()==1&&(kind==SceneTimingKind::none||kind==SceneTimingKind::settle))fit(picture,dst,area);
        }
        if(!enabled){current_=target_={};}
        float k=1.f-std::exp(-dt/kEaseSeconds);
        current_.z+=(target_.z-current_.z)*k;current_.tx+=(target_.tx-current_.tx)*k;current_.ty+=(target_.ty-current_.ty)*k;
        if(std::abs(current_.z-target_.z)<1e-4f&&std::abs(current_.tx-target_.tx)<1e-3f&&std::abs(current_.ty-target_.ty)<1e-3f)current_=target_;
        // world point p is drawn at base point tx + p z (Camera: f = 0, a = t)
        return {current_.z,0,0,current_.tx,current_.ty};
    }
private:
    struct State{float z=1,tx=0,ty=0;};
    State target_,current_;uint64_t last_=0;
    void fit(const t3knative::Picture& picture,const SDL_FRect& dst,const SDL_FRect& area){
        float x0=1e9f,y0=1e9f,x1=-1e9f,y1=-1e9f;
        for(const auto& op:picture.ops){
            if(op.kind!=t3knative::Op::kWeb||op.first>=picture.webs.size())continue;
            for(const auto& q:picture.webs[op.first].quads){x0=std::min(x0,q.x);x1=std::max(x1,q.x);y0=std::min(y0,q.y);y1=std::max(y1,q.y);}
        }
        if(!(x1>x0&&y1>y0))return;   // no web: the original view
        x0-=kWebMargin;y0-=kWebMargin;x1+=kWebMargin;y1+=kWebMargin;
        // the screen area in game pixels of the base picture
        const float sx=dst.w/360.f,sy=dst.h/240.f;
        const float ax0=(area.x-dst.x)/sx+kEdgeMargin,ax1=(area.x+area.w-dst.x)/sx-kEdgeMargin;
        const float ay0=(area.y-dst.y)/sy+kEdgeMargin,ay1=(area.y+area.h-dst.y)/sy-kEdgeMargin;
        const float z=std::min({(ax1-ax0)/(x1-x0),(ay1-ay0)/(y1-y0),kMaxZoom});
        if(!(z>1.f))return;          // the web already fills the screen
        // the web's centre at the area's centre
        target_.z=z;target_.tx=(ax0+ax1)/2-(x0+x1)/2*z;target_.ty=(ay0+ay1)/2-(y0+y1)/2*z;
    }
};
}
