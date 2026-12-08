#include "native_buffers.h"
#include "object_scanout.h"
#include <cmath>
#include <limits>
#include <type_traits>
#include <cstring>
#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace tempest2000 {
namespace {
constexpr unsigned width=384, height=280, bytes=width*height*2;
constexpr std::array<GameAddress,3> bases{0x100000,0x134800,0x50000};
int index(GameAddress a){
    if(a>=bases[0] && a<bases[1]+bytes)return a>=bases[1]?1:0;
    return a-bases[2]<bytes?2:-1;
}
const auto& palette(){
    static const auto table=[]{
        std::array<uint32_t,65536> t{};
        for(unsigned i=0;i<t.size();++i){
            const auto v=decode_jaguar_colour(uint16_t(i));
            t[i]=(v.red<<16)|(v.green<<8)|v.blue;
        }
        return t;
    }();
    return table;
}
uint16_t encode(uint32_t rgb){
    const int r=rgb>>16,g=(rgb>>8)&255,b=rgb&255;
    const int v=std::max({r,g,b});
    if(!v)return 0;
    static const auto hues=[]{
        std::array<uint8_t,32768> table{};
        for(unsigned i=0;i<table.size();++i){
            const int r=int(i>>10)*255/31,g=int((i>>5)&31)*255/31,b=int(i&31)*255/31;
            int best=std::numeric_limits<int>::max();
            for(int c=0;c<256;++c){
                const auto p=palette()[c*256+255];
                const int dr=r-int(p>>16),dg=g-int((p>>8)&255),db=b-int(p&255);
                const int distance=dr*dr+dg*dg+db*db;
                if(distance<best){table[i]=uint8_t(c);best=distance;}
            }
        }
        return table;
    }();
    return uint16_t(hues[((31*r/v)<<10)|((31*g/v)<<5)|(31*b/v)]*256+v);
}
uint32_t add(uint32_t a,uint32_t b){
    return (std::min(255u,(a>>16)+(b>>16))<<16)|
        (std::min(255u,((a>>8)&255)+((b>>8)&255))<<8)|std::min(255u,(a&255)+(b&255));
}
const auto& glow(){
    static const auto table=[]{
        std::array<float,1025> values{};
        for(unsigned i=0;i<values.size();++i){
            const double r2=i/64.;
            values[i]=float(.87*std::exp(-4*std::log(2.)*r2)+.13*std::exp(-.4*r2));
        }
        return values;
    }();
    return table;
}
const auto& photon_texture(){
    static const auto texture=[]{
        std::array<uint8_t,256*256> values{};
        for(int y=0;y<256;++y)for(int x=0;x<256;++x){
            const float dx=(x-127.5f)/32,dy=(y-127.5f)/32;
            values[y*256+x]=uint8_t(255*glow()[std::min(1024,int((dx*dx+dy*dy)*64))]+.5f);
        }
        return values;
    }();
    return texture;
}
}
NativeBuffers::Page* NativeBuffers::page(GameAddress address){
    const int i=index(address);
    return i<0?nullptr:&pages_[i];
}
NativeBuffers::Surface& NativeBuffers::writable(Page& p){
    if(!p.surface)p.surface=std::make_shared<Surface>(scale_);
    else if(p.surface.use_count()>1)p.surface=std::make_shared<Surface>(*p.surface);
    if(p.surface->samples.use_count()>1)
        p.surface->samples=std::make_shared<std::vector<uint32_t>>(*p.surface->samples);
    return *p.surface;
}
PhotonField* NativeBuffers::select(GameAddress a,bool solid){
    auto* p=page(a);
    if(!p || a!=bases[index(a)] || (!stars && !web && !(solid && solid_models && triangle_renderer)))return nullptr;
    p->pending.side_margin=gpu_pages?side_margin:0;
    p->pending.glowing_stars=stars;p->pending.enhanced_web=web;
    return &p->pending;
}
// Clears change which cells fall back to cartridge RAM. Captured pages
// share their colour samples until a draw actually changes the colours.
void NativeBuffers::discard_cells(Page& p,unsigned first,unsigned last){
    if(!p.surface || !p.surface->used || first==last)return;
    const auto& occupied=p.surface->occupied;
    if(!std::memchr(occupied.data()+first,1,last-first))return;
    const unsigned removed=unsigned(std::count(occupied.begin()+first,occupied.begin()+last,uint8_t(1)));
    if(p.surface.use_count()>1){
        if(removed==p.surface->used){p.surface.reset();return;}
        p.surface=std::make_shared<Surface>(*p.surface);
    }
    std::fill(p.surface->occupied.begin()+first,p.surface->occupied.begin()+last,0);
    p.surface->used-=removed;
}
void NativeBuffers::clear(GameAddress a,unsigned rows){
    rows=std::min(rows,height);
    if(auto* p=page(a);p && a==bases[index(a)]){
        for(auto& side:p->sides){
            if(!side || rows*scale_>=side->drawn_rows()){side.reset();continue;}
            if(side.use_count()>1)side=side->clone();
            const PageRect rect{0,0,width*scale_,rows*scale_};
            side->erase(std::span(&rect,1));
        }
        p->pending.reset();
        if(!p->gpu || rows*scale_>=p->gpu->drawn_rows()){p->gpu.reset();p->erased.clear();p->text.reset();}
        else invalidate(*p,0,rows*width);
        discard_cells(*p,0,rows*width);
    }
}
bool NativeBuffers::detailed(GameAddress a) const{
    const int i=index(a);
    return i>=0 && (pages_[i].gpu || (pages_[i].surface && pages_[i].surface->occupied[(a-bases[i])/2]));
}
uint32_t* NativeBuffers::cell(GameMemory& m,GameAddress base,Page& page,unsigned i){
    auto& s=writable(page);
    auto* samples=s.samples->data()+size_t(i)*scale_*scale_;
    if(!s.occupied[i]){
        const auto rgb=palette()[m.read_word(base+2*i)];
        std::fill_n(samples,scale_*scale_,rgb);
        s.occupied[i]=1;++s.used;
    }
    return samples;
}
void NativeBuffers::written(GameAddress a,uint32_t n){
    if(!n || (index(a)<0 && n<=4))return;
    if(gpu_pages){
        for(unsigned k=0;k<pages_.size();++k)if(pages_[k].gpu && a<bases[k]+bytes && uint64_t(a)+n>bases[k]){
            if(pages_[k].text)end_text(bases[k]);
            invalidate(pages_[k],(std::max(a,bases[k])-bases[k])/2,
                unsigned((std::min<uint64_t>(uint64_t(a)+n,bases[k]+bytes)-bases[k]+1)/2));
        }
    }
    for(unsigned k=0;k<pages_.size();++k){
        auto& p=pages_[k];
        if(!p.surface || !p.surface->used || a>=bases[k]+bytes || uint64_t(a)+n<=bases[k])continue;
        const auto first=(std::max(a,bases[k])-bases[k])/2;
        const auto last=unsigned((std::min<uint64_t>(uint64_t(a)+n,bases[k]+bytes)-bases[k]+1)/2);
        discard_cells(p,first,last);
    }
}
void NativeBuffers::readable(const GameMemory& m,GameAddress a,uint32_t n){
    if(queued_at(a,n))finish_queued(m);
    if(gpu_pages)for(unsigned k=0;k<pages_.size();++k)
        if(pages_[k].gpu && a<bases[k]+bytes && uint64_t(a)+n>bases[k])resolve(m,k);
    for(auto at=a&~1u;at<a+n;at+=2){
        if(!detailed(at))continue;
        auto& s=*page(at)->surface;
        const auto i=(at-bases[index(at)])/2,count=scale_*scale_;
        const uint32_t* pixels=s.samples->data()+size_t(i)*count;
        unsigned r=0,g=0,b=0;
        for(unsigned k=0;k<count;++k){r+=pixels[k]>>16;g+=(pixels[k]>>8)&255;b+=pixels[k]&255;}
        const auto rgb=((r/count)<<16)|((g/count)<<8)|(b/count);
        if(rgb==palette()[uint16_t(m.ram_[at]*256+m.ram_[at+1])])continue;
        const auto cry=encode(rgb);
        m.ram_[at]=uint8_t(cry>>8);m.ram_[at+1]=uint8_t(cry);
    }
}
void NativeBuffers::finish_queued(const GameMemory& m){
    for(auto a:bases)end_text(a);
    if(!queued_page_)return;
    const auto page=queued_page_;
    queued_page_=0;
    render(m,page,queued_);
}
void NativeBuffers::finish_job(GameMemory& m,GameAddress a){
    if((!m.batch_glows && !m.batch_pixel_art) || !triangle_renderer){flush(m,a);return;}
    auto* p=page(a);
    if(!p || a!=bases[index(a)])return;
    auto& f=p->pending;
    if(!f.web.triangles.empty()){flush(m,a);return;}
    if(f.stars.empty() && f.web.beams.empty())return;
    if(queued_page_ && queued_page_!=a)finish_queued(m);
    queued_page_=a;
    queued_.stars.insert(queued_.stars.end(),f.stars.begin(),f.stars.end());f.stars.clear();
    queued_.web.beams.insert(queued_.web.beams.end(),f.web.beams.begin(),f.web.beams.end());f.web.beams.clear();
}
void NativeBuffers::flush(GameMemory& m,GameAddress a){
    finish_queued(m);
    if(auto* p=page(a);p && a==bases[index(a)])render(m,a,p->pending);
}
void NativeBuffers::merge(const GameMemory& m,GameAddress a,const TriangleTile& tile,const uint32_t* pixels,size_t pitch){
    auto& surface=writable(*page(a));
    const auto* ram=m.ram_.data()+a;
    const auto& colours=palette();
    const int scale=int(scale_);
    if(tile.width<=0 || tile.height<=0)return;
    const auto apply=[&](auto factor){
        const int scale=factor;
        for(int y=0;y<tile.height;++y){
            const int py=tile.y+y;
            const int cell_row=(py/scale)*width;
            const int within=(py%scale)*scale;
            const auto* src=pixels+size_t(y)*pitch;
            const int right=tile.x+tile.width;
            for(int px=tile.x;px<right;){
                const int col=px/scale,stop=std::min(right,(col+1)*scale);
                const int i=cell_row+col;
                auto* samples=surface.samples->data()+size_t(i)*scale*scale;
                auto* dst=samples+within+px-col*scale;
#if defined(_M_X64) || defined(__SSE2__)
                if constexpr(std::is_same_v<decltype(factor),std::integral_constant<int,3>> ||
                             std::is_same_v<decltype(factor),std::integral_constant<int,4>>){
                if(stop-px==scale){
                    const auto load_row=[&](const uint32_t* data){
                        if constexpr(factor==4)return _mm_loadu_si128(reinterpret_cast<const __m128i*>(data));
                        else return _mm_set_epi32(0,int(data[2]),int(data[1]),int(data[0]));
                    };
                    const auto light=load_row(src);
                    if(_mm_movemask_epi8(_mm_cmpeq_epi8(light,_mm_setzero_si128()))==0xffff){
                        src+=scale;px=stop;continue;
                    }
                    const auto alpha=_mm_srli_epi32(light,24);
                    const bool additive=_mm_movemask_epi8(_mm_cmpeq_epi32(alpha,_mm_setzero_si128()))==0xffff;
                    const bool opaque=_mm_movemask_epi8(_mm_cmpeq_epi32(alpha,_mm_set1_epi32(255)))==(scale==4?0xffff:0xfff);
                    if(additive || opaque){
                        if(!surface.occupied[i]){
                            std::fill_n(samples,scale*scale,colours[ram[2*i]*256+ram[2*i+1]]);
                            surface.occupied[i]=1;++surface.used;
                        }
                        const auto result=additive?_mm_adds_epu8(light,load_row(dst)):
                            _mm_and_si128(light,_mm_set1_epi32(0xffffff));
                        if constexpr(factor==4)_mm_storeu_si128(reinterpret_cast<__m128i*>(dst),result);
                        else std::memcpy(dst,&result,3*sizeof(uint32_t));
                        src+=scale;px=stop;continue;
                    }
                }
                }
#endif
                for(;px<stop;++px,++src,++dst){
                    const auto rgba=*src;
                    if(!rgba)continue;
                    if(!surface.occupied[i]){
                        std::fill_n(samples,scale*scale,colours[ram[2*i]*256+ram[2*i+1]]);
                        surface.occupied[i]=1;++surface.used;
                    }
                    const auto coverage=rgba>>24;
                    if(coverage==255)*dst=rgba&0xffffff;
                    else if(coverage==0)*dst=add(*dst,rgba);
                    else{
                        const auto channel=[&](unsigned shift){
                            return std::min(255u,((rgba>>shift)&255)+(((*dst>>shift)&255)*(255-coverage)+127)/255);
                        };
                        *dst=(channel(16)<<16)|(channel(8)<<8)|channel(0);
                    }
                }
            }
        }
    };
    switch(scale){
    case 2:apply(std::integral_constant<int,2>{});break;
    case 3:apply(std::integral_constant<int,3>{});break;
    case 4:apply(std::integral_constant<int,4>{});break;
    default:apply(scale);
    }
}

TextSurface NativeBuffers::text_surface(GameMemory& m,GameAddress dest){
    const int n=index(dest);
    if(!gpu_pages || m.auditing_ || n<0 || dest!=bases[n])return {};
    if(queued_at(dest,bytes))finish_queued(m);
    auto& page=pages_[n];
    if(page.surface && page.surface->used)return {};
    TextSurface view{0,width,height,std::span(m.ram_).subspan(dest,bytes),{}};
    if(page.gpu){
        if(!page.text){
            prepare_page(page,true);
            page.text=page.gpu->begin_text(width,height);
        }
        if(!page.text)return {};
        view.texture=page.text.get();view.palette=palette().data();
    }
    return view;
}
void NativeBuffers::end_text(GameAddress dest){
    if(auto* p=page(dest);p && p->text){
        p->gpu->finish_text(*p->text);
        p->text.reset();
    }
}
void NativeBuffers::prepare_page(Page& p,bool writing){
    if(!p.gpu)return;
    if(p.text){p.gpu->finish_text(*p.text);p.text.reset();}
    if((writing || !p.erased.empty()) && p.gpu.use_count()>1)p.gpu=p.gpu->clone();
    if(!p.erased.empty()){p.gpu->erase(p.erased);p.erased.clear();}
}
void NativeBuffers::resolve(const GameMemory& m,unsigned n){
    auto& p=pages_[n];
    if(!p.gpu)return;
    prepare_page(p,false);
    TriangleTile tile;tile.width=width*scale_;tile.height=height*scale_;
    p.gpu->read([&](const uint32_t* pixels,size_t pitch){merge(m,bases[n],tile,pixels,pitch);});
    p.gpu.reset();
}
unsigned NativeBuffers::duel_center_x(const GameMemory& m,bool right){
    if(!m.native_buffers)return right?256:128;
    const int margin=int(m.native_buffers->side_margin);
    const int viewport=int(cartridge_visible_width(m.read_word(0x18d36)!=0))+2*margin;
    const int page_x=int16_t(m.read_word(address::beasties));
    return unsigned(std::lround(viewport*(right?.75:.25))-margin-page_x);
}
bool NativeBuffers::draw_blade(GameMemory& m,GameAddress dest,const HeatedBlade& blade){
    if(!gpu_pages || !solid_models || !triangle_renderer)return false;
    auto* p=page(dest);if(!p || dest!=bases[index(dest)])return false;
    finish_queued(m);
    if(!p->gpu)p->gpu=triangle_renderer->create_page(scale_);
    if(!p->gpu)return false;
    prepare_page(*p,true);
    return triangle_renderer->draw_blade(*p->gpu,blade);
}
bool NativeBuffers::draw_shot(GameMemory& m,GameAddress dest,unsigned variant,float cx,float cy,float spacing){
    if(!gpu_pages || !solid_models || !triangle_renderer)return false;
    auto* p=page(dest);
    if(!p || dest!=bases[index(dest)])return false;
    finish_queued(m);
    if(!p->gpu)p->gpu=triangle_renderer->create_page(scale_);
    if(!p->gpu)return false;
    prepare_page(*p,true);
    const unsigned atlas_row=variant?131:115;
    const auto art=m.region_bytes(0x83f400+2*(320*atlas_row+215),2*(320*15+16));
    if(side_margin){
        for(unsigned side=0;side<2;++side){
            const float radius=13*spacing;
            if(side ? cx+radius<320 : cx-radius>64)continue;
            auto& target=p->sides[side];
            if(!target)target=triangle_renderer->create_page(scale_);
            else if(target.use_count()>1)target=target->clone();
            if(target)triangle_renderer->draw_shot(*target,art,variant,cx+(side?-192:192),cy,spacing);
        }
    }
    return triangle_renderer->draw_shot(*p->gpu,art,variant,cx,cy,spacing);
}
bool NativeBuffers::ground_plane(GameMemory& m,GameAddress dest,GameAddress source,std::span<const GroundRow> rows,
                                 unsigned viewport_height,bool from_top){
    if(!gpu_pages || !web || !triangle_renderer || source!=0x884000)return false;
    auto* p=page(dest);if(!p || dest!=bases[index(dest)])return false;
    finish_queued(m);
    if(!p->gpu)p->gpu=triangle_renderer->create_page(scale_);
    if(!p->gpu)return false;
    prepare_page(*p,true);
    return triangle_renderer->ground_plane(*p->gpu,m.region_bytes(source,320*129*2),rows,scale_,viewport_height,from_top);
}
void NativeBuffers::resolve_all(const GameMemory& m){
    for(unsigned n=0;n<pages_.size();++n)resolve(m,n);
}
void NativeBuffers::invalidate(Page& p,unsigned first,unsigned last){
    if(!p.gpu)return;
    while(first<last){
        const auto col=first%width,row=first/width;
        const auto end=col || last-first<width?std::min(last,first+width-col):first+(last-first)/width*width;
        PageRect r{col*scale_,row*scale_,((end-1)%width+1)*scale_,((end-1)/width+1)*scale_};
        if(!p.erased.empty() && p.erased.back().top==r.top && p.erased.back().bottom==r.bottom && p.erased.back().right==r.left)
            p.erased.back().right=r.right;
        else p.erased.push_back(r);
        first=end;
    }
}
// Side textures share the main page's projection and lifetime. Their local
// x=0 corresponds to world-screen x=-192 (left) or +192 (right).
void NativeBuffers::render_sides(Page& page,const PhotonField& field,float horizontal){
    for(unsigned side=0;side<2;++side){
        PhotonField batch;
        const float dx=side ? -192.f : 192.f;
        auto visible=[&](float lo,float hi){
            return side ? hi>=320.f && lo<384.f+side_margin : lo<=64.f && hi>=-float(side_margin);
        };
        for(auto star:field.stars){
            const float halo=4*star.weight*horizontal;
            if(visible(star.x-halo,star.x+halo)){star.x+=dx;batch.stars.push_back(star);}
        }
        for(auto beam:field.web.beams){
            const float halo=4*beam.weight*horizontal;
            if(!visible(std::min(beam.first.x,beam.last.x)-halo,std::max(beam.first.x,beam.last.x)+halo))continue;
            beam.first.x+=dx;beam.last.x+=dx;batch.web.beams.push_back(beam);
        }
        for(auto tri:field.web.triangles){
            auto [lo,hi]=std::minmax({tri.points[0].x,tri.points[1].x,tri.points[2].x});
            if(!visible(lo,hi))continue;
            for(auto& point:tri.points)point.x+=dx;
            batch.web.triangles.push_back(tri);
        }
        if(batch.stars.empty() && batch.web.beams.empty() && batch.web.triangles.empty())continue;
        auto& target=page.sides[side];
        if(!target)target=triangle_renderer->create_page(scale_);
        else if(target.use_count()>1)target=target->clone();
        if(target)triangle_renderer->draw_page(*target,batch,scale_,horizontal);
    }
}
constexpr uint32_t side_cell=0x04000000u;
void NativeBuffers::extend_line(GameAddress data,int first_x,unsigned start_pixel,unsigned bitmap_width,unsigned margin,std::span<GameAddress> line)const{
    const int n=index(data);
    if(n<0 || !side_margin)return;
    const int cell=(data-bases[n])/2;
    const int origin=first_x-int(start_pixel)-cell%int(width);
    for(unsigned side=0;side<2;++side){
        if(!pages_[n].sides[side])continue;
        for(unsigned i=0;i<margin;++i){
            const auto dest=side ? line.size()-margin+i : i;
            if(int(dest)>=first_x && int(dest)<first_x+int(bitmap_width))continue;
            const int x=int(dest)-origin+(side?-192:192);
            if(x>=0 && x<int(width))
                line[dest]=side_cell|((2*n+side)<<20)|(cell/width*width+unsigned(x));
        }
    }
}
void NativeBuffers::render(const GameMemory& m,GameAddress a,PhotonField& f){
    auto& p=*page(a);
    if(f.stars.empty() && f.web.triangles.empty() && f.web.beams.empty())return;
    // Draw in original framebuffer coordinates. Each cell is materialized
    // from the most recent ordinary write before its first native sample.
    const int scale=int(scale_);
    const bool pal=(m.read_long(0xf03fd0)&32)!=0;
    const float horizontal=cartridge_visible_width(pal)/(pal?280.f*4/3:320.f);
    if(gpu_pages && triangle_renderer){
        if(side_margin)render_sides(p,f,horizontal);
        if(!p.gpu)p.gpu=triangle_renderer->create_page(scale_);
        if(p.gpu){
            prepare_page(p,true);
            if(triangle_renderer->draw_page(*p.gpu,f,scale,horizontal)){f.reset();return;}
            resolve(m,index(a));
        }
    }
    auto& surface=writable(p);
    const auto* ram=m.ram_.data()+a;
    const auto& colours=palette();
    const float inverse_scale=1.f/scale;
    auto span=[&](int row,float left,float right,auto sample,bool additive){
        const int start=std::max(0,int(std::floor((left+.5f)*scale)));
        const int end=std::min(int(width)*scale,int(std::ceil((right+.5f)*scale)));
        const float y=(row+.5f)*inverse_scale-.5f;
        const int source_row=row/scale;
        const unsigned within=(row-source_row*scale)*scale;
        int col=start;
        for(int i=source_row*width+start/scale;col<end;++i){
            const int base=(i-source_row*int(width))*scale;
            const int stop=std::min(end,base+scale);
            auto* pixels=surface.samples->data()+size_t(i)*scale*scale;
            for(;col<stop;++col){
                const auto rgb=sample((col+.5f)*inverse_scale-.5f,y);
                if(rgb==0xffffffff || (additive && !rgb))continue;
                if(!surface.occupied[i]){
                    std::fill_n(pixels,scale*scale,colours[ram[2*i]*256+ram[2*i+1]]);
                    surface.occupied[i]=1;++surface.used;
                }
                auto& pixel=pixels[within+col-base];
                pixel=additive?add(pixel,rgb):rgb;
            }
        }
    };
    auto rows=[&](float ymin,float ymax,auto draw){
        const int first=std::max(0,int(std::floor((ymin+.5f)*scale)));
        const int last=std::min(int(height)*scale,int(std::ceil((ymax+.5f)*scale)));
        for(int y=first;y<last;++y)draw(y,(y+.5f)/scale-.5f);
    };
    auto beam=[&](WebPoint start,WebPoint end,uint8_t hue,float weight){
        const float dx=end.x-start.x,dy=end.y-start.y;
        const float screen_dx=dx/horizontal,len=screen_dx*screen_dx+dy*dy;
        const float radius=4*weight;
        rows(std::min(start.y,end.y)-radius,std::max(start.y,end.y)+radius,[&](int row,float y){
            float left=std::min(start.x,end.x)-radius*horizontal,right=std::max(start.x,end.x)+radius*horizontal;
            if(std::abs(dy)>.001f){
                const float t=(y-start.y)/dy,extent=radius*(horizontal+std::abs(dx/dy));
                left=std::max(left,start.x+t*dx-extent);right=std::min(right,start.x+t*dx+extent);
            }
            span(row,left,right,[&](float x,float y){
                const float t=len?std::clamp(((x-start.x)/horizontal*screen_dx+(y-start.y)*dy)/len,0.f,1.f):0;
                const float ox=(x-start.x-t*dx)/horizontal,oy=y-start.y-t*dy;
                const float r2=(ox*ox+oy*oy)/(weight*weight);
                if(r2>=16)return 0u;
                const auto v=std::clamp(int((start.shade+t*(end.shade-start.shade))*glow()[unsigned(r2*64)]+.5f),0,255);
                return palette()[256*hue+v];
            },true);
        });
    };
    const auto merge_tile=[&](const TriangleTile& tile,const uint32_t* pixels,size_t pitch){
        merge(m,a,tile,pixels,pitch);
    };
    if(triangle_renderer && (!f.stars.empty() || !f.web.beams.empty())){
        if(triangle_renderer->rasterize_field(f,scale,horizontal,merge_tile)){
            f.stars.clear();f.web.triangles.clear();f.web.beams.clear();
            return;
        }
    }
    for(const auto& star:f.stars){
        const float radius=4*star.weight,texels=32/star.weight;
        const auto* tint=colours.data()+(star.colour&0xff00);
        const unsigned brightness=star.colour&255;
        rows(star.y-radius,star.y+radius,[&](int row,float y){
            const auto ty=std::clamp(int((y-star.y)*texels+128),0,255);
            const auto* profile=photon_texture().data()+ty*256;
            span(row,star.x-radius*horizontal,star.x+radius*horizontal,[&](float x,float){
                const auto tx=std::clamp(int((x-star.x)*texels/horizontal+128),0,255);
                return tint[(profile[tx]*brightness+127)/255];
            },true);
        });
    }
    if(triangle_renderer && !f.web.triangles.empty()){
        auto& tile=triangle_renderer->scratch;
        if(triangle_renderer->rasterize(f.web.triangles,scale,tile)){
            merge_tile(tile,tile.pixels.data(),tile.width);f.web.triangles.clear();
        }
    }
    for(const auto& tri:f.web.triangles){
        const auto [u,v,w]=tri.points;
        const float det=(v.x-u.x)*(w.y-u.y)-(v.y-u.y)*(w.x-u.x);
        if(std::abs(det)<.0001f)continue;
        rows(std::min({u.y,v.y,w.y}),std::max({u.y,v.y,w.y}),[&](int row,float){
            span(row,std::min({u.x,v.x,w.x}),std::max({u.x,v.x,w.x}),[&](float x,float y){
                const float b=((x-u.x)*(w.y-u.y)-(y-u.y)*(w.x-u.x))/det;
                const float c=((v.x-u.x)*(y-u.y)-(v.y-u.y)*(x-u.x))/det;
                if(b<0 || c<0 || b+c>1)return 0xffffffffu;
                if(tri.multicolour){
                    uint32_t rgb=0;
                    for(unsigned shift:{0u,8u,16u}){
                        float channel=0;
                        const float weights[]={1-b-c,b,c};
                        for(unsigned i=0;i<3;++i){
                            auto colour=palette()[256*tri.vertex_chroma[i]+255];
                            channel+=weights[i]*((colour>>shift)&255)*tri.points[i].shade/255;
                        }
                        rgb|=uint32_t(std::clamp(std::lround(channel),0l,255l))<<shift;
                    }
                    return rgb;
                }
                return palette()[256*tri.chroma+std::clamp(int(u.shade+b*(v.shade-u.shade)+c*(w.shade-u.shade)),0,255)];
            },false);
        });
    }
    for(const auto& line:f.web.beams)beam(line.first,line.last,line.chroma,line.weight);
    f.stars.clear();f.web.beams.clear();f.web.triangles.clear();
}
bool NativeBuffers::transfer(GameMemory& m,GameAddress src,GameAddress dst,bool transparent){
    if(queued_at(src,2) || queued_at(dst,2))finish_queued(m);
    if(gpu_pages && index(src)>=0)resolve(m,index(src));
    if(!detailed(src) || index(dst)<0)return false;
    if(gpu_pages)resolve(m,index(dst));
    const auto count=scale_*scale_;
    auto* target=cell(m,bases[index(dst)],*page(dst),(dst-bases[index(dst)])/2);
    const auto* source=page(src)->surface->samples->data()+size_t((src-bases[index(src)])/2)*count;
    for(unsigned j=0;j<count;++j)if(!transparent || source[j])target[j]=source[j];
    return true;
}
bool NativeBuffers::affine(GameMemory& m,GameAddress src,GameAddress dst,unsigned w,unsigned h,unsigned dx,unsigned dy,
        uint32_t x,uint32_t y,uint32_t ix,uint32_t iy,uint32_t rx,uint32_t ry,int delta){
    finish_queued(m);
    if(gpu_pages)resolve_all(m);
    if(index(src)<0 || index(dst)<0 || src!=bases[index(src)] || dst!=bases[index(dst)] || !page(src)->surface || !page(src)->surface->used)return false;
    const auto original=page(src)->surface;
    const auto data=std::span<const uint8_t>(m.ram_).subspan(src,bytes);
    const auto count=scale_*scale_;
    for(unsigned row=0;row<h;++row,x+=rx,y+=ry){
        uint32_t sx=x,sy=y;
        for(unsigned col=0;col<w;++col,sx+=ix,sy+=iy){
            if((sx>>16)>=w || (sy>>16)>=h)continue;
            auto* target=cell(m,dst,*page(dst),(row+dy)*width+col+dx);
            for(unsigned v=0;v<scale_;++v)for(unsigned u=0;u<scale_;++u){
                const int64_t fx=int32_t(sx)+(int64_t(int32_t(ix))*(2*u+1)+int64_t(int32_t(rx))*(2*v+1))/(2*scale_);
                const int64_t fy=int32_t(sy)+(int64_t(int32_t(iy))*(2*u+1)+int64_t(int32_t(ry))*(2*v+1))/(2*scale_);
                if(fx<0 || fy<0 || fx>=int64_t(w)*65536 || fy>=int64_t(h)*65536)continue;
                const unsigned index=unsigned(fy>>16)*width+unsigned(fx>>16);
                uint32_t rgb=original->occupied[index]?(*original->samples)[size_t(index)*count+(((fy&65535)*scale_)>>16)*scale_+(((fx&65535)*scale_)>>16)]:
                    palette()[data[2*index]*256+data[2*index+1]];
                if(delta){
                    const unsigned r=rgb>>16,g=(rgb>>8)&255,b=rgb&255,peak=std::max({r,g,b});
                    const unsigned intensity=std::clamp(int((int64_t(peak)*65536+delta)>>16),0,255);
                    if(peak)rgb=((r*intensity/peak)<<16)|((g*intensity/peak)<<8)|(b*intensity/peak);
                }
                target[v*scale_+u]=rgb;
            }
        }
    }
    return true;
}
void NativeBuffers::export_picture(const GameMemory& m,GameAddress base,unsigned rows,FrameImage& out,bool wide){
    const unsigned margin=wide?width/2:0;
    const unsigned stride=width+2*margin;
    if(gpu_pages){
        std::vector<GameAddress> sources(stride*rows);
        std::vector<uint16_t> raw(stride*rows);
        const auto* ram=m.ram_.data()+base;
        for(unsigned i=0;i<raw.size();++i){
            const int x=int(i%stride)-int(margin);
            const unsigned row=i/stride;
            if(x>=0 && x<int(width)){
                const auto cell=row*width+x;
                raw[i]=uint16_t(ram[2*cell]*256+ram[2*cell+1]);sources[i]=base+2*cell;
            }else{
                const unsigned side=x<0?0:1,n=index(base);
                if(pages_[n].sides[side])sources[i]=side_cell|((2*n+side)<<20)|(row*width+x+(side?-192:192));
            }
        }
        if(scan_gpu(raw,sources,stride,out))return;
    }
    resolve(m,index(base));out.gpu.reset();
    const auto& p=pages_.at(index(base));
    out.width=stride*scale_;out.height=rows*scale_;out.rgb.assign(size_t(out.width)*out.height,0);
    const auto* ram=m.ram_.data()+base;
    for(unsigned i=0;i<rows*width;++i){
        const auto* detail=p.surface && p.surface->occupied[i]?p.surface->samples->data()+size_t(i)*scale_*scale_:nullptr;
        const auto colour=palette()[ram[2*i]*256+ram[2*i+1]];
        auto* dst=out.rgb.data()+size_t(i/width)*scale_*out.width+(margin+i%width)*scale_;
        for(unsigned y=0;y<scale_;++y,dst+=out.width){
            if(detail)std::copy_n(detail+y*scale_,scale_,dst);
            else std::fill_n(dst,scale_,colour);
        }
    }
}
void NativeBuffers::store_menu_side(GameAddress base,unsigned side,const FrameImage& image){
    if(!gpu_pages || !image.gpu)return;
    auto& target=page(base)->sides.at(side);
    // A menu pass overwrites every visible row, so it needs no history copy.
    if(!target || target.use_count()>1)target=triangle_renderer->create_page(scale_);
    if(target && !triangle_renderer->store_page(*target,*image.gpu,image.width,image.height))target.reset();
}
void NativeBuffers::store_picture(GameAddress base,unsigned rows,const FrameImage& image){
    const bool wide=image.width==2*width*scale_;
    const unsigned origin=wide?width*scale_/2:0;
    if((!wide && image.width!=width*scale_) || image.height!=rows*scale_)throw std::logic_error("Feedback image dimensions changed");
    page(base)->sides={}; // Feedback replaces the scene with a cartridge-sized image.
    if(gpu_pages && image.gpu){
        auto& p=*page(base);
        if(!p.gpu)p.gpu=triangle_renderer->create_page(scale_);
        if(p.gpu){
            prepare_page(p,true);
            if(triangle_renderer->store_page(*p.gpu,*image.gpu,width*scale_,image.height,origin)){
                if(wide)for(unsigned side=0;side<2;++side){
                    auto target=triangle_renderer->create_page(scale_);
                    if(target && triangle_renderer->store_page(*target,*image.gpu,width*scale_,image.height,side*width*scale_))
                        p.sides[side]=std::move(target);
                }
                discard_cells(p,0,rows*width);
                return;
            }
        }
        FrameImage copy=image;copy.gpu->download(copy.rgb);copy.gpu.reset();store_picture(base,rows,copy);return;
    }
    invalidate(*page(base),0,rows*width);
    auto& surface=writable(*page(base));
    for(unsigned i=0;i<rows*width;++i){
        auto* dest=surface.samples->data()+size_t(i)*scale_*scale_;
        const auto* src=image.rgb.data()+size_t(i/width)*scale_*image.width+origin+(i%width)*scale_;
        for(unsigned y=0;y<scale_;++y,src+=image.width)std::copy_n(src,scale_,dest+y*scale_);
        if(!surface.occupied[i]){surface.occupied[i]=1;++surface.used;}
    }
}
void NativeBuffers::resize(unsigned scale){
    if(!scale || scale==scale_)return;
    for(auto& p:pages_)p.sides={};
    for(auto& p:pages_){
        if(!p.surface || !p.surface->used){p.surface.reset();continue;}
        auto next=std::make_shared<Surface>(scale);
        next->used=p.surface->used;
        next->occupied=p.surface->occupied;
        for(unsigned cell=0;cell<width*height;++cell){
            if(!next->occupied[cell])continue;
            const auto* src=p.surface->samples->data()+size_t(cell)*scale_*scale_;
            auto* dst=next->samples->data()+size_t(cell)*scale*scale;
            for(unsigned y=0;y<scale;++y)for(unsigned x=0;x<scale;++x){
                const unsigned sx=(2*x+1)*scale_/(2*scale),sy=(2*y+1)*scale_/(2*scale);
                dst[y*scale+x]=src[sy*scale_+sx];
            }
        }
        p.surface=std::move(next);
    }
    scale_=scale;
}
namespace {
constexpr GameAddress mixed_cell=0x80000000u,mirror_cell=0x40000000u, layered_cell=0x20000000u;
constexpr GameAddress sample_block=0x10000000u;
}
uint32_t NativeBuffers::sample(GameAddress token,uint32_t colour,unsigned x,unsigned y,std::span<const uint32_t> mixed)const{
    if(token&layered_cell){
        const auto* pair=mixed.data()+(token&~layered_cell);
        const auto top=sample(pair[2],pair[3],x,y,mixed);
        return top?top:sample(pair[0],pair[1],x,y,mixed);
    }
    if(!token || (!(token&mixed_cell) && !detailed(token&~mirror_cell)))return colour;
    if(token&mixed_cell)return mixed[(token&~mixed_cell)+y*scale_+x];
    if(token&mirror_cell)x=scale_-1-x;
    const auto a=token&~mirror_cell;
    const auto i=index(a);
    return (*pages_[i].surface->samples)[size_t((a-bases[i])/2)*scale_*scale_+y*scale_+x];
}
GameAddress NativeBuffers::composite(GameAddress behind,uint16_t backdrop,GameAddress source,uint16_t colour,
        bool transparent,bool offset,bool reflected,std::vector<uint32_t>& mixed,const GameMemory* memory){
    // (collection) A see-through object may also land on one already layered ("Excellent" over "2 MORE FOR
    // WARP"): the GPU scan walks the chain, so no page is read back (20 ms at 1080p). At most 4 deep.
    const auto depth=[&](GameAddress t){unsigned d=0;while((t&layered_cell) && d<4){t=mixed[t&~layered_cell];++d;}return d;};
    if(memory && gpu_pages && transparent && !offset && source && (behind || backdrop) &&
       (!(behind&layered_cell) || (triangle_renderer && triangle_renderer->nested_layers() && depth(behind)<4))){
        const auto first=GameAddress(mixed.size());
        mixed.insert(mixed.end(),{behind,palette()[backdrop],source|(reflected?mirror_cell:0),palette()[colour]});
        return layered_cell|first;
    }
    if(memory && gpu_pages && (offset || (transparent && source && (behind || backdrop)))){
        if(source)resolve(*memory,index(source));
        if(behind&layered_cell)resolve_all(*memory);
        else if(behind && !(behind&mixed_cell))resolve(*memory,index(behind&~mirror_cell));
        if(source && !detailed(source))source=0;
        if(behind && !(behind&(mixed_cell|layered_cell)) && !detailed(behind&~mirror_cell))behind=0;
    }
    if(reflected && source)source|=mirror_cell;
    if(!source && transparent && !colour)return behind;
    if(!offset && (!transparent || !source || (!behind && !backdrop)))return source;
    if(!source && !behind)return 0;
    const auto first=mixed.size();
    const auto ground=palette()[backdrop],ink=palette()[colour];
    for(unsigned y=0;y<scale_;++y)for(unsigned x=0;x<scale_;++x){
        const auto under=sample(behind,ground,x,y,mixed),over=sample(source,ink,x,y,mixed);
        if(transparent && !(source?over:colour)){mixed.push_back(under);continue;}
        if(offset)mixed.push_back(palette()[offset_jaguar_colour(behind?encode(under):backdrop,source?encode(over):colour)]);
        else mixed.push_back(over);
    }
    return mixed_cell|GameAddress(first);
}
bool NativeBuffers::scan_gpu(std::span<const uint16_t> raw,std::span<const GameAddress> sources,unsigned w,FrameImage& out,std::span<const uint32_t> mixed){
    if(!gpu_pages)return false;
    for(auto a:bases)end_text(a);
    std::array<RasterPage*,3> layers{};
    std::array<std::vector<uint8_t>,3> overwritten;
    for(unsigned n=0;n<pages_.size();++n){
        const auto& page=pages_[n];layers[n]=page.gpu.get();
        if(!page.gpu || page.erased.empty())continue;
        // Scanout can select a newer RAM pixel directly. Avoid cloning and
        // clearing a captured texture simply to display a text overlay.
        auto& mask=overwritten[n];mask.resize(width*height);
        for(const auto& r:page.erased){
            const unsigned x=r.left/scale_,right=r.right/scale_,bottom=r.bottom/scale_;
            for(unsigned y=r.top/scale_;y<bottom;++y)std::fill_n(mask.data()+width*y+x,right-x,uint8_t(1));
        }
    }
    if(!layers[0] && !layers[1] && !layers[2] &&
       std::none_of(pages_.begin(),pages_.end(),[](const Page& page){return page.sides[0] || page.sides[1];}))return false;
    std::vector<uint32_t> map(raw.size()*2);
    // Each screen cell names either a GPU page, a block of CPU-owned detail,
    // or a transparent object over a second cell. Extras follow the map in
    // the same upload, so a small score strip never reads back the playfield.
    auto descriptor=[&](GameAddress token,uint32_t base){
        std::array<uint32_t,2> result{base,0};
        if((token&side_cell) && !(token&(mixed_cell|layered_cell))){result[1]=token;return result;}
        if(!token)return result;
        const uint32_t* pixels=nullptr;
        if(token&mixed_cell)pixels=mixed.data()+(token&~mixed_cell);
        else{
            const auto addr=token&~mirror_cell;
            const int n=index(addr);
            const unsigned cell=(addr-bases[n])/2;
            const auto& page=pages_[n];
            if(page.surface && page.surface->occupied[cell])
                pixels=page.surface->samples->data()+size_t(cell)*scale_*scale_;
            if(layers[n] && (overwritten[n].empty() || !overwritten[n][cell]))
                result[1]=(token&mirror_cell)|((n+1)<<20)|cell;
        }
        if(pixels){
            const auto block=uint32_t(map.size()/2);
            if(result[1]){
                result[0]=block;result[1]|=0x08000000u;
            }else result[1]=sample_block|(token&mirror_cell)|block;
            for(unsigned j=0;j<scale_*scale_;j+=2){
                map.push_back(pixels[j]);
                map.push_back(j+1<scale_*scale_?pixels[j+1]:0);
            }
        }
        return result;
    };
    // a layered cell: two records {under, over}; under may itself be layered (collection: nested, see composite)
    const auto layered=[&](auto& self,GameAddress token)->std::array<uint32_t,2>{
        const auto* pair=mixed.data()+(token&~layered_cell);
        const auto under=(pair[0]&layered_cell)?self(self,pair[0]):descriptor(pair[0],pair[1]);
        const auto over=descriptor(pair[2],pair[3]);
        const auto at=uint32_t(map.size()/2);
        map.insert(map.end(),{under[0],under[1],over[0],over[1]});
        return {0u,layered_cell|at};
    };
    for(size_t i=0;i<raw.size();++i){
        const auto token=sources[i];
        if(token&layered_cell){
            const auto cell=layered(layered,token);
            map[2*i+1]=cell[1];
        }else{
            const auto cell=descriptor(token,palette()[raw[i]]);
            map[2*i]=cell[0];map[2*i+1]=cell[1];
        }
    }
    std::array<RasterPage*,6> side_pages{};
    if(side_margin)for(unsigned n=0;n<3;++n)for(unsigned side=0;side<2;++side)
        side_pages[n*2+side]=pages_[n].sides[side].get();
    out.gpu=triangle_renderer->scan_pages(layers,side_pages,map,w,unsigned(raw.size()/w),scale_);
    if(!out.gpu)return false;
    out.width=w*scale_;out.height=unsigned(raw.size()/w)*scale_;out.rgb.clear();return true;
}
void NativeBuffers::scan(std::span<const uint16_t> raw,std::span<const GameAddress> sources,unsigned w,FrameImage& out,
                         std::span<const uint32_t> mixed)const{
    out.gpu.reset();out.width=w*scale_;out.height=unsigned(raw.size()/w)*scale_;out.rgb.resize(size_t(out.width)*out.height);
    // Fixed-size copies and fills avoid a library call per expanded cell row.
    const auto expand=[&](auto factor){
        const unsigned n=factor;
        for(unsigned i=0;i<raw.size();++i){
            const auto a=sources[i];
            if(a&layered_cell){
                auto* dst=out.rgb.data()+size_t(i/w)*n*out.width+(i%w)*n;
                for(unsigned y=0;y<n;++y)for(unsigned x=0;x<n;++x)
                    dst[y*out.width+x]=sample(a,0,x,y,mixed);
                continue;
            }
            const auto address=a&~(mirror_cell|mixed_cell);
            const auto* detail=(a&mixed_cell)?mixed.data()+address:(a && detailed(address)?pages_[index(address)].surface->samples->data()+
                size_t((address-bases[index(address)])/2)*n*n:nullptr);
            auto* dst=out.rgb.data()+size_t(i/w)*n*out.width+(i%w)*n;
            const auto flat=detail?0u:palette()[raw[i]];
            for(unsigned y=0;y<n;++y,dst+=out.width){
                if(detail && (a&mirror_cell))std::reverse_copy(detail+y*n,detail+(y+1)*n,dst);
                else if(detail)std::copy_n(detail+y*n,n,dst);
                else std::fill_n(dst,n,flat);
            }
        }
    };
    switch(scale_){
    case 1:expand(std::integral_constant<unsigned,1>{});break;
    case 2:expand(std::integral_constant<unsigned,2>{});break;
    case 3:expand(std::integral_constant<unsigned,3>{});break;
    case 4:expand(std::integral_constant<unsigned,4>{});break;
    case 5:expand(std::integral_constant<unsigned,5>{});break;
    default:expand(scale_);
    }
}
}
