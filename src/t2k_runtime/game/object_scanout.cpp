#include "render_profile.h"
#include "object_scanout.h"
#include "photon_field.h"
#include "native_buffers.h"
#include <algorithm>
#include <bit>
#include <stdexcept>

namespace tempest2000 {
uint16_t offset_jaguar_colour(uint16_t background,uint16_t offset) {
    const auto add=[](unsigned a,unsigned b,unsigned sign) {
        const auto delta=int(b^sign)-int(sign);
        return unsigned(std::clamp(int(a)+delta,0,int(2*sign-1)));
    };
    return uint16_t(add(background>>12,offset>>12,8)<<12 |
                    add((background>>8)&15,(offset>>8)&15,8)<<8 |
                    add(background&255,offset&255,128));
}

namespace {
void bitmap(GameMemory& m,GameAddress object,uint32_t high,uint32_t low,
            const JaguarPalette& palette,JaguarLine& line,int horizontal_offset) {
    const auto control=m.read_long(object+8),geometry=m.read_long(object+12);
    const auto depth=(geometry>>12)&7;
    if(depth>4)throw std::runtime_error("Unexpected true-colour Jaguar bitmap");
    const unsigned bits=1u<<depth,per_phrase=64/bits;
    const auto pitch=(geometry>>15)&7,stride=(geometry>>18)&1023;
    const auto phrases=((control&63)<<4)|(geometry>>28);
    const auto base_index=(control>>5)&(256-(1u<<std::min(bits,8u)));
    const auto start_pixel=((control>>17)&63)/bits;
    const auto data=(high>>8)&0xfffff8;
    const bool reflected=control&0x2000,modified=control&0x4000,transparent=control&0x8000;
    int x=int((geometry&4095)^2048)-2048+horizontal_offset;
    if(!m.scan_sides.empty() && bits==16 && pitch==1 && stride==96 && !reflected && phrases>=64)
        m.native_buffers->extend_line(data,x,start_pixel,phrases*per_phrase-start_pixel,horizontal_offset,m.scan_sides);
    const bool hud=horizontal_offset && bits==16 && data>=GameMemory::hud_sheet &&
        data<GameMemory::hud_sheet+2*m.hud_anchors.size();
    // Android composites contiguous 16-bit playfield rows from RAM. Resolve
    // page ownership once per row, including the transparent overlay.
    // The high-score artwork and lettering occupy the transparent third bitmap.
    const bool score_sheet=m.native_buffers && m.native_buffers->score_sprite_feed &&
                           data>=0x50000 && data<0x50000+384*280*2;
    std::span<const uint8_t> occupied;
    if(m.scanout_read && !m.scan_line.empty() && bits==16 && pitch==1 && !reflected && !modified && !hud &&
       m.native_buffers->scan_row_detail(data,phrases*4,occupied)){
        const auto bytes=m.ram_bytes(data,phrases*8);
        const int first=std::max(int(start_pixel),int(start_pixel)-x);
        const int last=std::min(int(phrases*4),int(m.scan_line.size())-x+int(start_pixel));
        for(int i=first;i<last;++i){
            const int col=x+i-int(start_pixel);
            const auto colour=uint16_t(bytes[2*i]*256+bytes[2*i+1]);
            const auto source=((!occupied.empty() && occupied[i]) || (score_sheet && colour))?data+2*i:0;
            if(transparent && !colour && !source)continue;
            auto& dest=m.scan_line[col];
            if(!m.scan_sides.empty()){
                auto& behind=m.scan_sides[col];
                if(!dest && source && transparent)dest=behind;
                if(!transparent || colour || dest==behind)behind=0;
            }
            dest=transparent && source && (dest || line[col])?
                m.native_buffers->composite(dest,line[col],source,colour,true,false,false,*m.scan_mixed,&m):source;
            if(!transparent || colour)line[col]=colour;
        }
    }else for(unsigned phrase=0;phrase<phrases;++phrase) {
        const auto address=data+8*phrase*pitch;
        const uint64_t packed=(uint64_t(m.read_long(address))<<32)|m.read_long(address+4);
        for(unsigned i=phrase?0:start_pixel;i<per_phrase;++i,x+=reflected?-1:1) {
            // The OP's reflected span stops before column zero, even when
            // that column would hold the last pixel of a complete phrase.
            const auto source=address+2*i;
            const auto cell=(source-GameMemory::hud_sheet)/2;
            const int dest_x=hud && cell<m.hud_anchors.size()?x+m.hud_anchors[cell]*horizontal_offset:x;
            if(dest_x<0 || dest_x>=int(line.size()) || (reflected && x==horizontal_offset))continue;
            const auto pixel=unsigned(packed>>((per_phrase-i-1)*bits))&((1u<<bits)-1);
            const auto colour=bits==16?uint16_t(pixel):palette[base_index|pixel];
            if(unsigned(dest_x)<m.scan_line.size()){
                const bool native=bits==16 && (m.native_buffers->detailed(source) || (score_sheet && pixel));
                if(!transparent || pixel || native){
                    auto& dest=m.scan_line[dest_x];
                    if(!m.scan_sides.empty()){
                        auto& behind=m.scan_sides[dest_x];
                        if(!dest && native && transparent && !modified)dest=behind;
                        if(!transparent || pixel || dest==behind)behind=0;
                    }
                    if(!native && !modified)dest=0;
                    else dest=m.native_buffers->composite(dest,line[dest_x],native?source:0,colour,transparent,modified,reflected,*m.scan_mixed,&m);
                }
            }
            if(transparent&&!pixel)continue;
            line[dest_x]=modified?offset_jaguar_colour(line[dest_x],colour):colour;
        }
    }
    m.write_long(object,((data+8*stride)<<8)|(high&0x7ff));
    m.write_long(object+4,low-0x4000);
}
}
JaguarRgb decode_jaguar_colour(uint16_t cry) {
    // Full-intensity RGB primaries, indexed by the two chroma nibbles.
    // Measured once from BigPEmu's CRY display conversion. Intermediate
    // intensities use integer division, including the full-scale endpoint.
    static constexpr std::array<uint32_t,256> chroma={
        0x0000ff,0x0011ff,0x0022ff,0x0033ff,0x0044ff,0x0055ff,0x0066ff,0x0077ff,
        0x0088ff,0x0099ff,0x00aaff,0x00bbff,0x00ccff,0x00ddff,0x00eeff,0x00ffff,
        0x2200ff,0x2213ff,0x2226ff,0x2239ff,0x224dff,0x2260ff,0x2273ff,0x2286ff,
        0x229aff,0x22adff,0x22c0ff,0x22d3ff,0x22e7ff,0x22faff,0x13fff0,0x00ffdd,
        0x4400ff,0x4415ff,0x442bff,0x4440ff,0x4456ff,0x446bff,0x4481ff,0x4496ff,
        0x44acff,0x44c1ff,0x44d7ff,0x44ecff,0x40fffc,0x2bffe6,0x15ffd0,0x00ffbb,
        0x6600ff,0x6617ff,0x662fff,0x6647ff,0x665fff,0x6677ff,0x668eff,0x66a6ff,
        0x66beff,0x66d6ff,0x66eeff,0x5ffff8,0x47ffe0,0x2fffc8,0x17ffb1,0x00ff99,
        0x8700ff,0x871aff,0x8734ff,0x874eff,0x8768ff,0x8782ff,0x879cff,0x87b6ff,
        0x87d0ff,0x87eaff,0x82fff9,0x68ffdf,0x4effc5,0x34ffab,0x1aff91,0x00ff77,
        0xa900ff,0xa91cff,0xa938ff,0xa955ff,0xa971ff,0xa98dff,0xa9aaff,0xa9c6ff,
        0xa9e2ff,0xaaffff,0x8dffe3,0x71ffc6,0x55ffaa,0x38ff8d,0x1cff71,0x00ff55,
        0xcb00ff,0xcb1eff,0xcb3dff,0xcb5bff,0xcb7aff,0xcb99ff,0xcbb7ff,0xcbd6ff,
        0xcbf4ff,0xb7ffeb,0x99ffcc,0x7affad,0x5bff8f,0x3dff70,0x1eff51,0x00ff33,
        0xed00ff,0xed20ff,0xed41ff,0xed62ff,0xed83ff,0xeda4ff,0xedc5ff,0xede6ff,
        0xe6fff7,0xc5ffd6,0xa4ffb5,0x83ff94,0x62ff73,0x41ff52,0x20ff31,0x00ff11,
        0xff00ed,0xff20ed,0xff41ed,0xff62ed,0xff83ed,0xffa4ed,0xffc5ed,0xffe6ed,
        0xf7ffe6,0xd6ffc5,0xb5ffa4,0x94ff83,0x73ff62,0x52ff41,0x31ff20,0x11ff00,
        0xff00cb,0xff1ecb,0xff3dcb,0xff5bcb,0xff7acb,0xff99cb,0xffb7cb,0xffd6cb,
        0xfff4cb,0xebffb7,0xccff99,0xadff7a,0x8fff5b,0x70ff3d,0x51ff1e,0x33ff00,
        0xff00a9,0xff1ca9,0xff38a9,0xff55a9,0xff71a9,0xff8da9,0xffaaa9,0xffc6a9,
        0xffe2a9,0xffffaa,0xe3ff8d,0xc6ff71,0xaaff55,0x8dff38,0x71ff1c,0x55ff00,
        0xff0087,0xff1a87,0xff3487,0xff4e87,0xff6887,0xff8287,0xff9c87,0xffb687,
        0xffd087,0xffea87,0xf9ff82,0xdfff68,0xc5ff4e,0xabff34,0x91ff1a,0x77ff00,
        0xff0066,0xff1766,0xff2f66,0xff4766,0xff5f66,0xff7766,0xff8e66,0xffa666,
        0xffbe66,0xffd666,0xffee66,0xf8ff5f,0xe0ff47,0xc8ff2f,0xb1ff17,0x99ff00,
        0xff0044,0xff1544,0xff2b44,0xff4044,0xff5644,0xff6b44,0xff8144,0xff9644,
        0xffac44,0xffc144,0xffd744,0xffec44,0xfcff40,0xe6ff2b,0xd0ff15,0xbbff00,
        0xff0022,0xff1322,0xff2622,0xff3922,0xff4d22,0xff6022,0xff7322,0xff8622,
        0xff9a22,0xffad22,0xffc022,0xffd322,0xffe722,0xfffa22,0xf0ff13,0xddff00,
        0xff0000,0xff1100,0xff2200,0xff3300,0xff4400,0xff5500,0xff6600,0xff7700,
        0xff8800,0xff9900,0xffaa00,0xffbb00,0xffcc00,0xffdd00,0xffee00,0xffff00,
    };
    const auto colour=chroma[cry>>8];
    const unsigned intensity=cry&255;
    const auto channel=[&](unsigned shift) {
        return uint8_t(((colour>>shift)&255)*intensity/255);
    };
    return {channel(16),channel(8),channel(0)};
}

GameAddress compose_jaguar_line(GameMemory& m,GameAddress list,uint16_t vc,
                         const JaguarPalette& palette,JaguarLine& line,int horizontal_offset) {
    auto object=list;
    for(unsigned visits=0;visits<1024;++visits){
        const auto high=m.read_long(object),low=m.read_long(object+4);
        const auto y=(low>>3)&2047;
        const auto link=(list&0xc00000u)|((high&0x7ff)<<11)|((low>>21)&0x7f8);
        switch(low&7){
        case 0:
            if(vc>=y && ((low>>14)&1023))bitmap(m,object,high,low,palette,line,horizontal_offset);
            object=link;break;
        case 2:
            if(y==2047||y==vc)return object+8;
            object+=8;break;
        case 3:{
            const auto condition=(low>>14)&7;
            if(condition>2)throw std::runtime_error("Unexpected Jaguar branch condition");
            const bool take=condition==0?(vc==y||y==2047):condition==1?y>vc:y<vc;
            object=take?link:object+8;break;
        }
        case 4:return 0;
        default:throw std::runtime_error("Unexpected Jaguar display object");
        }
    }
    throw std::runtime_error("Jaguar scanline did not reach its stop object");
}
void scan_jaguar_frame(GameMemory& m,GameAddress list,uint16_t first_vc,
                       const JaguarPalette& palette,uint16_t background,unsigned width,
                       std::span<uint16_t> pixels,int horizontal_offset) {
    profile::Timer timer(profile::object_scan);
    JaguarLine line;
    if (!width || width>line.size() || pixels.size()%width)
        throw std::invalid_argument("Invalid Jaguar frame dimensions");
    std::array<GameAddress,720> sides;
    auto vc=first_vc;
    for(size_t i=0;i<pixels.size();i+=width,vc+=2) {
        if(m.scan_sources)m.scan_line=std::span<GameAddress>(*m.scan_sources).subspan(i,width);
        if(horizontal_offset && !m.scan_line.empty()){
            m.scan_sides=std::span(sides).first(width);
            std::fill(m.scan_sides.begin(),m.scan_sides.end(),0u);
        }
        line.fill(background);
        if(compose_jaguar_line(m,list,vc,palette,line,horizontal_offset))
            throw std::runtime_error("GPU interrupt in retail display list");
        for(unsigned x=0;x<m.scan_sides.size();++x)
            if(m.scan_sides[x] && !m.scan_line[x] && line[x]==background)m.scan_line[x]=m.scan_sides[x];
        std::copy_n(line.begin(),width,pixels.begin()+i);
    }
    m.scan_line={};m.scan_sides={};
}

}
