#include "editor/render.h"
#include <iostream>

// The strict static CLI cannot preload a shim. Link the same production editor
// objects with test-only syscall wrappers and exercise its scoped signal path.
int main(int argc,char **argv) {
  if (argc!=3) return 2;
  try {
    auto result=freej_edit::render_command(freej_edit::load_project(argv[1]),argv[2]);
    std::cout<<result.dump()<<'\n';
    return 0;
  } catch (const freej_edit::Error &error) {
    std::cout<<freej_edit::Json(freej_edit::Json::Object{{"error",
        freej_edit::Json::Object{{"code",error.code}}}}).dump()<<'\n';
    return 1;
  } catch (const std::exception &error) {
    std::cerr<<error.what()<<'\n';
    return 2;
  }
}
