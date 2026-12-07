#include "editor/render.h"
#include "editor/mix.h"
#include <algorithm>
#include <fstream>
#include <iostream>

int main(int argc,char **argv) {
  using namespace freej_edit;
  if (argc!=4) return 2;
  try {
    auto project=load_project(argv[1]);
    const auto found=std::find_if(project.layouts.begin(),project.layouts.end(),
        [&](const auto &layout){return layout.id==argv[2];});
    if (found==project.layouts.end()) return 2;
    auto source=review_picture_source(project,*found);
    std::int64_t frame;
    std::size_t n=0;
    while (std::cin>>frame) {
      const auto request=project.request(frame);
      const auto picture=source->prepare(request,source->resolve(request));
      const auto path=std::filesystem::path(argv[3])/(std::to_string(n++)+".rgb");
      std::ofstream output(path,std::ios::binary);
      for (auto pixel:picture->pixels) for (int shift:{16,8,0}) output.put((pixel>>shift)&255);
      if (!output) return 1;
    }
    return 0;
  } catch (const std::exception &error) { std::cerr<<error.what()<<'\n'; return 1; }
}
