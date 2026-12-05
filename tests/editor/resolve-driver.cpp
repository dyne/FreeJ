#include "editor/media.h"
#include <iostream>

int main(int argc,char **argv) {
  try {
    if (argc<3) return 2;
    auto info=freej_edit::inspect(argv[1]);
    auto frames=freej_edit::scan_video(info.path,info.first_video);
    freej_edit::Json::Array result;
    for (int i=2;i<argc;++i) {
      auto index=std::stoll(argv[i]);
      auto linear=freej_edit::read_picture(info.path,info.first_video,frames,index,true);
      auto seek=freej_edit::read_picture(info.path,info.first_video,frames,index);
      result.emplace_back(freej_edit::Json::Object{{"index",std::int64_t(index)},
          {"linear",freej_edit::digest_bytes(linear.rgb.data(),linear.rgb.size())},
          {"seek",freej_edit::digest_bytes(seek.rgb.data(),seek.rgb.size())}});
    }
    std::cout<<freej_edit::Json(result).dump()<<'\n'; return 0;
  } catch (const std::exception &error) { std::cerr<<error.what()<<'\n'; return 1; }
}
