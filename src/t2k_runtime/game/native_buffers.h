#pragma once
#include "photon_field.h"
#include "text_renderer.h"
#include "gpu_framebuffer.h"
#include <array>
#include <memory>
#include <cstdlib>
#include <utility>

namespace tempest2000 {
// Each original pixel owns a square of display samples. RAM is the backing
// store for cells that have only received original-format writes.
class NativeBuffers {
    struct Surface {
        unsigned used=0;
        std::vector<uint8_t> occupied;
        std::shared_ptr<std::vector<uint32_t>> samples;
        explicit Surface(unsigned scale):occupied(384*280),samples(std::make_shared<std::vector<uint32_t>>(384*280*scale*scale)){}
    };
    struct Page { std::array<std::shared_ptr<FrameImage>,2> side_images; std::array<std::shared_ptr<RasterPage>,2> sides; PhotonField pending; std::shared_ptr<Surface> surface; std::shared_ptr<RasterPage> gpu; std::vector<PageRect> erased; std::shared_ptr<RasterText> text; };
    std::array<Page,3> pages_;
    unsigned scale_;
    PhotonField queued_;
    GameAddress queued_page_=0;
    void prepare_page(Page&,bool writing);
    void resolve(const GameMemory&,unsigned page);
    void merge(const GameMemory&,GameAddress,const TriangleTile&,const uint32_t*,size_t);
    static void discard_cells(Page&,unsigned first,unsigned last);
    void invalidate(Page&,unsigned first,unsigned last);
    void render_sides(Page&,const PhotonField&,float horizontal);
    std::pair<unsigned,unsigned> side_columns(unsigned side)const;   // (collection) first column, count
    std::shared_ptr<RasterPage> new_side_page(unsigned side);
    bool side_check=std::getenv("T2KN_SIDE_CHECK")!=nullptr;
    void render_cpu_field(const GameMemory&,GameAddress,PhotonField&,float horizontal);
    void render(const GameMemory&,GameAddress,PhotonField&);
    Page* page(GameAddress address);
    Surface& writable(Page&);
    uint32_t* cell(GameMemory&,GameAddress,Page&,unsigned);
public:
    TriangleRasterizer* triangle_renderer=nullptr;
    bool gpu_pages=false;
    bool score_sprite_feed=false;
    unsigned side_margin=0;
    void extend_line(GameAddress data,int first_x,unsigned start_pixel,unsigned bitmap_width,unsigned margin,std::span<GameAddress> line) const;
    bool stars=true,web=true,solid_models=true;
    explicit NativeBuffers(unsigned scale):scale_(scale){}
    PhotonField* select(GameAddress,bool solid=false);
    static unsigned duel_center_x(const GameMemory&,bool right);
    bool draw_blade(GameMemory&,GameAddress,const HeatedBlade&);
    bool draw_shot(GameMemory&,GameAddress,unsigned,float,float,float);
    bool ground_plane(GameMemory&,GameAddress,GameAddress,std::span<const GroundRow>,unsigned,bool);
    void end_text(GameAddress);
    TextSurface text_surface(GameMemory&,GameAddress);
    // (collection) A copy of a page set made while the game has text open shares those text layers; the copy drops
    // them without finishing (the game still writes to them; finishing would unmap them under it).
    void forget_open_text(){for(auto& p:pages_)p.text.reset();}
    void resolve_all(const GameMemory&);
    bool scan_gpu(std::span<const uint16_t>,std::span<const GameAddress>,unsigned,FrameImage&,std::span<const uint32_t> mixed={});
    void clear(GameAddress,unsigned rows=280);
    void written(GameAddress,uint32_t);
    void readable(const GameMemory&,GameAddress,uint32_t);
    void flush(GameMemory&,GameAddress);
    void finish_job(GameMemory&,GameAddress,bool more_faces=false);
    void finish_queued(const GameMemory&);
    bool queued_at(GameAddress address,uint32_t n)const{
        return queued_page_ && address<queued_page_+384*280*2 && uint64_t(address)+n>queued_page_;
    }
    bool transfer(GameMemory&,GameAddress src,GameAddress dst,bool transparent=false);
    bool affine(GameMemory&,GameAddress src,GameAddress dst,unsigned width,unsigned height,unsigned dx,unsigned dy,
                uint32_t x,uint32_t y,uint32_t ix,uint32_t iy,uint32_t rx,uint32_t ry,int delta);
    bool detailed(GameAddress address) const;
    bool scan_row_detail(GameAddress address,unsigned count,std::span<const uint8_t>& occupied)const;
    unsigned scale() const {return scale_;}
    void resize(unsigned scale);
    void export_picture(const GameMemory&,GameAddress,unsigned rows,FrameImage&,bool wide=false);
    void store_picture(GameAddress,unsigned rows,const FrameImage&);
    GameAddress composite(GameAddress behind,uint16_t backdrop,GameAddress source,uint16_t colour,
                          bool transparent,bool offset,bool reflected,std::vector<uint32_t>& mixed,const GameMemory* memory=nullptr);
    void scan(std::span<const uint16_t>,std::span<const GameAddress>,unsigned width,FrameImage&,
              std::span<const uint32_t> mixed={}) const;
private:
    uint32_t sample(GameAddress,uint32_t colour,unsigned x,unsigned y,std::span<const uint32_t>) const;
};
}
