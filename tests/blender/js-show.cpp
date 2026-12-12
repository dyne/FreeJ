#include <context.h>
#include <jsparser.h>
#include <sdl_screen.h>
#include <blender_layer.h>
#include <jsparser_data.h>
#include <js/CompilationAndEvaluation.h>
#include <js/CompileOptions.h>
#include <js/SourceText.h>
#include <js/GCAPI.h>
#include <callbacks_js.h>
#include "frame_storage.h"
#include <filesystem>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

namespace {
void require(bool ok,const char* why) {if(!ok)throw std::runtime_error(why);}
}
void blender_js_show(const char* source,const char* assets) {
    Context context;require(context.js,"native interpreter");
#ifdef FREEJ_WITH_BLENDER
    const bool no_context=std::getenv("FREEJ_BLENDER_JS_NO_CONTEXT")!=nullptr;
    const auto show=std::filesystem::absolute(std::filesystem::path(source)/(no_context?"js-no-context.js":"js-show.js"));
    struct Restore {std::filesystem::path path=std::filesystem::current_path();~Restore(){std::filesystem::current_path(path);}} restore;
    std::filesystem::current_path(assets);
    std::filesystem::copy_file(std::filesystem::path(source)/"fixtures/duplicate-names.glb","duplicate.glb");
    auto screen=std::make_unique<SdlScreen>();
    require(screen->init(128,96,32)&&context.add_screen(screen.get()),"attach actual SDL screen");
    auto* viewport=screen.release();context.poll_events=true;context.fps.set(1000);
    const auto id=context.js->open_show(show.c_str());require(id,"load ordinary JS show");
    if(no_context) {
        require(context.js->unload_show(id),"unload failed-open source");
        std::puts("PASS blender-js-no-context: actionable EGL error reached ordinary show script");return;
    }
    BlenderLayer* deck=nullptr;
    for(auto* layer=viewport->layers.begin();layer;layer=static_cast<Layer*>(layer->next))
        if(std::string_view(layer->get_name())=="blender-js")deck=dynamic_cast<BlenderLayer*>(layer);
    require(deck,"normal show owns native BlenderLayer");
    context.js->with_owner([&]{
        JsRealmScope realm(*context.js->global_runtime);auto* cx=context.js->global_context;
        JS::PrepareForFullGC(cx);JS::NonIncrementalGC(cx,JS::GCOptions::Shrink,JS::GCReason::API);
    });
    unsigned frames=0;
    for(auto expected:{0xffff0000u,0u,0xffff0000u,0xff0000ffu,0xffff0000u,0xffff0000u}) {
        context.cafudda(0);
        const auto lease=freej_engine::FrameAccess::layer(*deck);
        require(lease&&lease->pixels[67*128+33]==expected,"exact script sample has independent native sentinel pixels");
        require((static_cast<const std::uint32_t*>(viewport->get_surface())[67*128+33]&0xffffff)==(expected&0xffffff),
                "ordinary viewport composites the same callback frame");
        require(deck->frameInfo().seconds==(frames==1?.9:0),"same callback publication time");
        ++frames;
    }
    require(context.js->unload_show(id)&&viewport->layers.len()==0,"unload joins and releases native layer");
    std::printf("PASS blender-js-show: frames=%u real show loading, native pixels, controls, seek, reopen, stale/ambiguous handles, GC and unload\n",frames);
#else
    context.js->with_owner([&]{
        auto* cx=context.js->global_context;JsRealmScope realm(*context.js->global_runtime);
        const std::string source="if(typeof BlenderLayer !== 'undefined') throw Error('BlenderLayer leaked into OFF');";
        JS::CompileOptions options(cx);JS::SourceText<mozilla::Utf8Unit> text;JS::RootedValue result(cx);
        require(text.init(cx,source.data(),source.size(),JS::SourceOwnership::Borrowed)&&JS::Evaluate(cx,options,text,&result),"OFF constructor absent");
    });
    require(!Factory<Layer>::new_instance("BlenderLayer"),"OFF factory absent");
    std::puts("PASS blender-js-absent: disabled native runtime has no constructor or factory");
#endif
}
