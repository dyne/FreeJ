#include <context.h>
#include <jsparser.h>
#include <screen.h>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <cstring>
#include <vector>

int main(int argc,char **argv) {
  try {
    if(argc!=3) throw std::runtime_error("expected script and raw output");
    Context context;
    auto *screen=context.script_screen("soft");
    if(!screen || !screen->init(32,16,32) || !context.add_screen(screen))
      throw std::runtime_error("initialize screen");
    auto show=context.js->open_show(argv[1]);
    if(!show || !context.quit) throw std::runtime_error("execute picture show");
    // A real presentation tick must retain the graph sample after ordinary blits.
    screen->clear();screen->blit_layers();
    std::ofstream out(argv[2],std::ios::binary);
    for(unsigned y=0;y<screen->geo.h;++y)
      out.write(static_cast<const char *>(screen->coords(0,y)),screen->geo.w*4);
    if(!out) throw std::runtime_error("capture presentation");
    out.close();
    std::vector<uint32_t> first(32*16);
    std::memcpy(first.data(),screen->get_surface(),first.size()*4);
    if(!context.js->unload_show(show)) throw std::runtime_error("unload picture show");
    std::memset(screen->get_surface(),0,first.size()*4);
    screen->blit_layers();
    auto *pixels=static_cast<uint32_t *>(screen->get_surface());
    for(size_t n=0;n<first.size();++n) if(pixels[n]) throw std::runtime_error("retired show retained picture output");
    context.quit=false;
    show=context.js->open_show(argv[1]);
    if(!show || !context.quit) throw std::runtime_error("reenter picture show");
    screen->blit_layers();
    if(std::memcmp(first.data(),screen->get_surface(),first.size()*4)) throw std::runtime_error("show reentry pixels differ");
    if(!context.js->unload_show(show)) throw std::runtime_error("unload second picture show");
    return 0;
  } catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
}
