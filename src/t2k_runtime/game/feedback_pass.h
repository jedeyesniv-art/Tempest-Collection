#pragma once
#include "photon_field.h"
#include <algorithm>
#include <cmath>


namespace tempest2000 {
// Inverse map in framebuffer edge coordinates: z' = a*z + b.
struct FeedbackMap {
    double real,imag,x,y,fade;
    int32_t row_x=0,row_y=0;
    bool cartridge_cells=false;
    double phase=1;
};
class FeedbackShader {
public:
    virtual ~FeedbackShader()=default;
    virtual bool paint_logo(FrameImage&,std::span<const uint32_t>,unsigned,unsigned,double,double,double,double){return false;}
    virtual bool begin_interval(const FrameImage& src,const FrameImage& dst,uint64_t){return begin(src,dst);}
    virtual bool begin(const FrameImage& source,const FrameImage& destination)=0;
    virtual bool wide_menu_warp(const FrameImage&,const FrameImage&,unsigned,FrameImage&){return false;}
    virtual bool menu_warp(const FrameImage&,const FrameImage&,unsigned,FrameImage&,int origin=0){return false;}
    virtual bool evaluate(FeedbackMap map,unsigned scale,FrameImage& result)=0;
};
}
