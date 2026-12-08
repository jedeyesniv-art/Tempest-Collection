#include "gpu_storage.h"
#include "native_buffers.h"
#include "gpu_framebuffer.h"
#include "feedback_renderer.h"
#include "particle_renderer.h"
#include "polygon_renderer.h"
#include "text_renderer.h"
#include "vector_transform.h"
#include <stdexcept>
#include <sstream>
namespace tempest2000 {
void submit_gpu_draw(GameMemory& m,GameAddress program,bool particle_pixels,bool feedback_history,GameAddress claw,
                     std::source_location where) {
    m.prepare_submission(program,m.read_long(0xf03ffc));
    // gpuload retains the resident program between consecutive text draws.
    constexpr GameAddress resident=0xefa0;
    if (m.read_long(resident)!=program) {
        m.write_long(resident,program);
        const auto start=m.read_long(program), length=m.read_long(program+4)&~1u;
        m.issue_blit(BlitTransfer::CopyPhrases,length/2,1);
        for (uint32_t offset=0;offset<length;offset+=2)
            m.write_word(start+offset,m.read_word(program+8+offset));
    }
    const auto selector=m.read_long(0xf03ffc);
    m.begin_gpu_work(program,selector);
    if(m.gpu_capture){
        // (collection) the remaster renderer: a site id from the file and line, never a ROM address
        uint32_t site=2166136261u;
        for(const char* c=where.file_name();*c;++c)site=(site^uint8_t(*c))*16777619u;
        site=0x01000000u|((site^(where.line()*2654435761u))&0xffffffu);
        if(m.gpu_capture(m,program,site)){m.finish_gpu_work(program,selector);return;}
    }
    const auto dst=m.read_long(0xf03ff8);
    auto* previous=m.photons;
    if(m.native_buffers)m.photons=m.native_buffers->select(dst,(program==0x81eb52 && selector==0) || ((program==0x81ca4a || program==0x81d0da) && selector==2));
    auto* field=m.photons;
    const size_t stars=field?field->stars.size():0,beams=field?field->web.beams.size():0,
                 triangles=field?field->web.triangles.size():0;
    execute_gpu_storage(m,{program,dst,selector,particle_pixels,feedback_history,claw});
    if(field && m.draw_role!=DrawRole::other){   // (collection) what this job drew: web_picture.h DrawRole
        for(size_t i=stars;i<field->stars.size();++i)field->stars[i].role=m.draw_role;
        for(size_t i=beams;i<field->web.beams.size();++i)field->web.beams[i].role=m.draw_role;
        for(size_t i=triangles;i<field->web.triangles.size();++i)field->web.triangles[i].role=m.draw_role;
    }
    if(m.native_buffers)m.native_buffers->finish_job(m,dst);
    m.photons=previous;
    m.finish_gpu_work(program,selector);
}

void execute_gpu_storage(GameMemory& memory,const GpuStorageRequest& request) {
    switch(request.program) {
    case 0x81a526: // llama
        if(request.selector==0)clear_vector_framebuffer(memory,request.framebuffer,memory.read_long(0xf03fd0));
        else if(request.selector==3)render_starfield(memory,request.framebuffer,false);
        else render_vector_object(memory,request.framebuffer,request.claw);
        return;
    case 0x81afae: // goat
        if(request.selector==0)clear_vector_framebuffer(memory,request.framebuffer,0);
        else if(request.selector==3)render_starfield(memory,request.framebuffer,true);
        else if(request.selector==4)prepare_viewer_matrix(memory);
        else render_matrix_vector_object(memory,request.framebuffer);
        return;
    case 0x81bbfa: // antelope
        if(request.selector==1 || request.selector==6)render_ripple_warp(memory,request.framebuffer,request.selector==6);
        else if(request.selector==2)render_scale_rotate(memory,request.framebuffer,request.feedback_history);
        else if(request.selector==3 || request.selector==4)render_landscape(memory,request.framebuffer,request.selector==4);
        else render_antelope_pattern(memory,request.framebuffer,request.selector);
        return;
    case 0x81ca4a: // camel
        render_camel_polygon(memory,request.framebuffer,request.selector,request.particle_pixels);
        return;
    case 0x81d0da: // xcamel: default selectors route to its single-pixel operation.
        if(request.selector==0 || request.selector>=5) {
            render_xcamel_particles(memory,request.framebuffer,request.selector);
            return;
        }
        if(request.selector>=1&&request.selector<=4){render_xcamel_polygon(memory,request.framebuffer,request.selector);return;}
        break;
    case 0x81de12: // stoat does not dispatch on selector.
        render_text(memory,request.framebuffer);
        return;
    case 0x81e10e: // ox
        if (request.selector==0 || request.selector>4) {
            render_segmented_line(memory,request.framebuffer);
            return;
        }
        if(request.selector==1) {render_ox_ground_plane(memory,request.framebuffer);return;}
        if(request.selector==2) {render_ox_tunnel_arcs(memory,request.framebuffer);return;}
        if(request.selector==3) {
            render_ox_point_model(memory,request.framebuffer);
            return;
        }
        if(request.selector==4) {
            render_ox_sphere(memory,request.framebuffer);
            return;
        }
        break;
    case 0x81eb52: // horse
        if(request.selector==1 || request.selector==2)
            render_horse_particles(memory,request.framebuffer,request.selector);
        else render_solid_polygon_object(memory,request.framebuffer,request.claw);
        return;
    case 0x81f6a2: // donky
        if (request.selector==1) {
            render_star_plane(memory,request.framebuffer);
            return;
        }
        render_solid_web(memory,request.framebuffer);
        return;
    }
    std::ostringstream message;
    message<<"Unreconstructed GPU storage request: program $"<<std::hex
           <<request.program<<", selector $"<<request.selector;
    throw std::runtime_error(message.str());
}
}
