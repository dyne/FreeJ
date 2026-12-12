#include "blender_raster.hpp"
#include "engine/frame_storage.h"
#include <context.h>
#include <sdl_screen.h>
#include <blitter.h>
#include <frei0r_freej.h>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <set>
#include <cstdlib>
#include <algorithm>
#include <mutex>

using namespace freej::blender;
namespace {
int checks{};
std::string stage;
void check(bool value,const std::string& reason) { ++checks; if(!value) throw std::runtime_error(reason); }
void color(std::uint32_t actual,std::uint32_t expected,const char* why) {
    for(int s:{0,8,16,24}) check(std::abs(int(actual>>s&255)-int(expected>>s&255))<=2,
        std::string(why)+" actual="+std::to_string(actual)+" expected="+std::to_string(expected));
}
Handle camera(RasterSession& raster) {
    Handle id;
    raster.edit([&](Scene& scene) { check(scene.cameras().size()==1,"one camera"); id=scene.cameras()[0].node; });
    return id;
}
using XY=std::array<double,2>;
using Triangle=std::array<XY,3>;
// CPU oracle uses only fixture coordinates and elementary glTF projection.
// Skip a 2-pixel edge band; remaining samples must agree across the whole image.
void coverage(const RasterFrame& frame,const std::vector<Triangle>& triangles,bool red=true) {
    int interior=0,clear=0;
    for(unsigned y=0;y<frame.height;++y) for(unsigned x=0;x<frame.width;++x) {
        bool inside=false,edge=false;
        const XY p{2*(x+.5)/frame.width-1,1-2*(y+.5)/frame.height};
        for(const auto& t:triangles) {
            auto cross=[](XY a,XY b) { return a[0]*b[1]-a[1]*b[0]; };
            auto sub=[](XY a,XY b) { return XY{a[0]-b[0],a[1]-b[1]}; };
            const double area=cross(sub(t[1],t[0]),sub(t[2],t[0]));
            const double a=cross(sub(t[1],p),sub(t[2],p))/area;
            const double b=cross(sub(t[2],p),sub(t[0],p))/area;
            const double c=1-a-b;
            if(a>0 && b>0 && c>0) inside=true;
            for(int i=0;i<3;++i) {
                const auto u=t[i],v=t[(i+1)%3];
                const double dx=(v[0]-u[0])*frame.width/2,dy=(v[1]-u[1])*frame.height/2;
                const double px=(p[0]-u[0])*frame.width/2,py=(p[1]-u[1])*frame.height/2;
                if(std::abs(dx*py-dy*px)/std::hypot(dx,dy)<2) edge=true;
            }
        }
        if(edge) continue;
        const auto pixel=frame.pixels[y*frame.width+x];
        if(inside) { ++interior; if(red) color(pixel,0xffff0000,"projected interior"); else check(pixel>>24==255,"textured interior alpha"); }
        else { ++clear; check(pixel==0,"outside projected frustum/triangle must be transparent"); }
    }
    check(interior>0 && clear>100,"projection oracle samples "+stage+" interior="+std::to_string(interior)+" clear="+std::to_string(clear));
}
std::vector<Triangle> triangles(bool perspective,double aspect=2,double shift=0) {
    std::vector<Triangle> result;
    for(double z:{0.,-2.}) {
        Triangle t;
        const std::array<XY,3> vertices{XY{0,0},XY{1.5,0},XY{.25,1}};
        for(int i=0;i<3;++i) {
            const auto v=vertices[i];
            t[i]=perspective?XY{(4-z+v[0])/(6*aspect),(v[1]-3-shift)/6}:XY{(1+v[0])/2,v[1]};
        }
        result.push_back(t);
    }
    return result;
}
std::vector<Triangle> fitted(unsigned w,unsigned h,double front_shift=0) {
    const double radius=std::sqrt(.75*.75+.5*.5+1);
    const double half=std::min(std::atan(std::tan(M_PI/8)*w/h),M_PI/8);
    const double distance=radius*1.1/std::sin(half);
    std::vector<Triangle> result;
    for(double z:{0.,-2.}) {
        Triangle t; const std::array<XY,3> vertices{XY{1,0},XY{2.5,0},XY{1.25,1}};
        for(int i=0;i<3;++i) { const double depth=-1+distance-z;
            t[i]={(vertices[i][0]+(z==0?front_shift:0)-1.75)/(depth*std::tan(M_PI/8)*w/h),(vertices[i][1]-.5)/(depth*std::tan(M_PI/8))}; }
        result.push_back(t);
    }
    return result;
}
struct Input : Layer {
    std::vector<std::uint32_t> write;
    Input(unsigned w,unsigned h) { check(init(w,h,32),"init input layer"); opened=true; }
    void publish(const RasterFrame& frame) { write=frame.pixels; publish_frame(write.data()); }
    void solid(std::uint32_t value) { write.assign(geo.w*geo.h,value); publish_frame(write.data()); }
    void *feed() override { return write.data(); }
};
void composite(const RasterFrame& frame) {
    Context context; SdlScreen screen;
    std::shared_ptr<Freior> provider; // outlive every instance, also on failure
    check(context.init() && screen.init(frame.width,frame.height,32),"real SDL compositor init");
    Input background(frame.width,frame.height), source(frame.width,frame.height);
    check(screen.add_layer(&background) && screen.add_layer(&source) && source.set_blit("SRCALPHA"),"real layer placement");
    source.publish(frame);
    const auto lease=freej_engine::FrameAccess::layer(source);
    color(lease->pixels[16*64+32],0x80ff0000,"layer straight alpha/orientation");
    for(auto under:{0xff000000u,0xffffffffu}) {
        background.solid(under); screen.clear(); screen.blit_layers();
        color(*static_cast<std::uint32_t*>(screen.coords(32,16)),under==0xff000000u?0xff800000:0xffff7f7f,"real background composite");
        color(*static_cast<std::uint32_t*>(screen.coords(32,47)),under,"clear lower pixel");
    }
    auto* invert=context.filters.search("Invert0r");
    if(!invert) if(const auto* module=std::getenv("FREEJ_BLENDER_TEST_INVERT")) {
        provider=std::make_shared<Freior>(); std::string path=module;
        check(provider->open(path.data()),"open existing directory Invert0r"); invert=provider.get();
    }
    check(invert,"existing Invert0r required (install provider or set FREEJ_BLENDER_TEST_INVERT)");
    auto* filter=invert->apply(&source); check(filter,"apply existing filter");
    source.publish(frame);
    color(freej_engine::FrameAccess::layer(source)->pixels[16*64+32],0x8000ffff,"existing filter preserves straight alpha");
    source.publish(frame);
    color(freej_engine::FrameAccess::layer(source)->pixels[16*64+32],0x8000ffff,"fresh filter-write storage");
    color(lease->pixels[16*64+32],0x80ff0000,"published lease remains immutable");
    color(frame.pixels[16*64+32],0x80ff0000,"renderer input remains immutable");
    background.solid(0xff000000); screen.clear(); screen.blit_layers();
    color(*static_cast<std::uint32_t*>(screen.coords(32,16)),0xff008080,"filtered real compositor");
    { std::lock_guard lock(source.filters); delete filter; }
    screen.rem_layer(&source); screen.rem_layer(&background);
}
}
int main(int argc,char** argv) {
    try {
        check(argc==3,"source and derived fixtures required");
        const std::filesystem::path source=argv[1],derived=argv[2]; std::string error;
        RasterSession raster(128,96,true);
        const auto renderer=raster.renderer_name();
        check(renderer.find("llvmpipe")!=std::string::npos || renderer.find("softpipe")!=std::string::npos,"explicit Mesa renderer");
        std::cout<<"renderer="<<renderer<<'\n';
        std::thread::id owner;
        raster.edit([&](Scene&) { owner=std::this_thread::get_id(); });
        check(owner!=std::this_thread::get_id(),"dedicated owner thread");
        check(raster.open(source/"fixtures/static.glb",error),error);
        for(auto size:{std::pair{128u,96u},std::pair{192u,96u}}) {
            raster.resize(size.first,size.second);
            const auto texture=raster.render(0); coverage(texture,fitted(size.first,size.second),false);
            std::set<std::uint32_t> colors;
            unsigned light=0;
            for(auto p:texture.pixels) if(p>>24) { colors.insert(p); light+=(p&0xffffff)!=0; }
            // Blender authored nearest-neighbor sampling of a 2x2 image.
            check(colors.size()>=3 && light>40,"model-only nearest texture detail under neutral rig");
            // Independent barycentric UV samples in the nearer triangle:
            // u=b, v=1-c, original image bottom red/green, top blue/yellow.
            const auto t=fitted(size.first,size.second)[0];
            const std::array<XY,3> bary{XY{.2,.2},XY{.65,.15},XY{.1,.7}};
            for(unsigned channel=0;channel<3;++channel) {
                const double b=bary[channel][0],c=bary[channel][1];
                const double nx=t[0][0]*(1-b-c)+t[1][0]*b+t[2][0]*c;
                const double ny=t[0][1]*(1-b-c)+t[1][1]*b+t[2][1]*c;
                const unsigned x=(nx+1)*size.first/2,y=(1-ny)*size.second/2;
                const auto p=texture.pixels[y*size.first+x];
                std::cout<<"texture "<<size.first<<'x'<<size.second<<" RGB channel "<<channel<<" ARGB="<<std::hex<<p<<std::dec<<'\n';
                // The authored material is PBR, so allow its small achromatic
                // dielectric reflection while asserting the known base color.
                for(unsigned j=0;j<3;++j) check(j==channel ? (p>>(16-8*j)&255)>80 : (p>>(16-8*j)&255)<40,
                    "Blender nearest texture orientation/color oracle pixel="+std::to_string(p)+" channel="+std::to_string(channel));
            }
        }
        check(raster.open(derived/"static.glb",error),error);
        for(auto size:{std::pair{128u,96u},std::pair{192u,96u}}) {
            raster.resize(size.first,size.second); coverage(raster.render(0),fitted(size.first,size.second));
            raster.edit([&](Scene& scene) { PartControls control; control.position[0]=.4;
                check(scene.set_controls({scene.generation(),0},control,error),error); });
            coverage(raster.render(.5),fitted(size.first,size.second,.4));
            raster.edit([&](Scene& scene) { check(scene.clear_controls({scene.generation(),0},error),error); });
        }
        for(const auto kind:{"perspective-camera","orthographic-camera","automatic-camera"}) {
            check(raster.open(derived/(std::string(kind)+".glb"),error),error);
            const auto id=camera(raster); check(raster.camera(id,error),error);
            for(auto size:{std::pair{256u,192u},std::pair{384u,192u}}) {
                stage=std::string(kind)+" "+std::to_string(size.first);
                raster.resize(size.first,size.second);
                const bool perspective=std::string(kind)!="orthographic-camera";
                const double aspect=std::string(kind)=="automatic-camera"?double(size.first)/size.second:2;
                coverage(raster.render(0),triangles(perspective,aspect));
                if(perspective) {
                    raster.edit([&](Scene& scene) { PartControls control; control.position[1]=4;
                        check(scene.set_controls({scene.generation(),3},control,error),error); });
                    coverage(raster.render(0),triangles(true,aspect,1));
                    raster.edit([&](Scene& scene) { check(scene.clear_controls({scene.generation(),3},error),error); });
                }
            }
        }
        // A known punctual light faces +X surfaces; the reversed light must
        // produce black opaque geometry. Any fallback would violate that oracle.
        check(raster.open(derived/"toward-light.glb",error),error);
        check(raster.camera(camera(raster),error),error);
        const auto lit=raster.render(0);
        check(raster.open(derived/"away-light.glb",error),error);
        check(raster.camera(camera(raster),error),error);
        const auto away=raster.render(0);
        unsigned brighter=0,opaque=0;
        for(std::size_t i=0;i<lit.pixels.size();++i) if(lit.pixels[i]>>24) {
            ++opaque; if((lit.pixels[i]&0xffffff)!=(away.pixels[i]&0xffffff)) ++brighter;
            check((away.pixels[i]&0xffffff)==0,"authored light suppresses neutral fallback");
        }
        check(opaque>100 && brighter>100,"known light changes illumination opaque="+std::to_string(opaque)+" brighter="+std::to_string(brighter));
        raster.resize(128,96); check(raster.open(derived/"depth.glb",error),error);
        coverage(raster.render(0),fitted(128,96));
        // Original half-transparent mark uses an explicit glTF camera; mutate
        // only its camera metadata through the private scene access is avoided:
        // the fixture companion supplies it to the same validated open path.
        check(raster.open(derived/"transparent.glb",error),error);
        raster.resize(64,64); check(raster.camera(camera(raster),error),error);
        const auto transparent=raster.render(0);
        check(!raster.open(source/"missing.glb",error),"failed open diagnostic");
        check(raster.render(0).pixels==transparent.pixels,"failed open preserves camera and pixels");
        check(!raster.camera(Handle{transparent.generation+100,0},error),"reject stale camera");
        check(raster.render(0).pixels==transparent.pixels,"failed camera preserves pixels");
        bool invalid=false; try { raster.resize(0,20); } catch(const std::invalid_argument&) { invalid=true; }
        check(invalid && raster.render(0).pixels==transparent.pixels,"invalid resize preserves targets");
        composite(transparent);
        raster.close();
        bool closed=false; try { raster.render(); } catch(const std::runtime_error&) { closed=true; }
        check(closed,"close retires scene on owner");
        check(raster.open(derived/"transparent.glb",error),error);
        check(raster.camera(camera(raster),error),error);
        check(raster.render(0).pixels==transparent.pixels,"same-context reopen restores pixels");
        raster.edit([&](Scene&) { check(owner==std::this_thread::get_id(),"one owner after resize/reopen"); });
        std::cout<<"blender-layer-pixels: "<<checks<<" checks passed; 1 executed, 0 failed, 0 skipped\n";
    } catch(const std::exception& e) { std::cerr<<"check "<<checks<<": "<<e.what()<<'\n'; return 1; }
}
