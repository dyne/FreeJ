#include "editor/render.h"
#include <iostream>

int main(int argc,char **argv) {
  using namespace freej_edit;
  if (argc!=4) return 2;
  try {
    // Match ordinary file delivery, including an unwatched media source.
    auto project=load_project(argv[1]);
    project.select_layout(std::string(argv[2]));
    std::cout<<Json(Json::Object{{"loaded",true},{"view",project.picture_view()}}).dump()<<std::endl;
    std::string proceed;
    if (!std::getline(std::cin,proceed) || proceed!="render") return 2;
    std::cout<<render(project,argv[3]).dump()<<std::endl;
    return 0;
  } catch (const Error &error) {
    std::cout<<Json(Json::Object{{"ok",false},{"error",Json::Object{
        {"code",error.code},{"field",error.field},{"message",error.message}}}}).dump()<<std::endl;
    return 2;
  } catch (const std::exception &error) {
    std::cerr<<error.what()<<'\n';
    return 1;
  }
}
