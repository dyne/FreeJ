#include "editor/frei0r_evaluation.h"
#include <iostream>
#include <stdexcept>
using namespace freej_edit;
namespace {
void require(bool ok,const char *reason) {if(!ok) throw std::runtime_error(reason);}
void unknown(const Json &binding) {
  require(binding.null(),"foreign bundle inherited pinned binding");
  for(const char *id:{"brightness","delay0r","rgbnoise"}) {
    auto policy=detail::evaluation_policy(id,binding);
    require(std::get<std::string>(policy.at("repeatability").value)=="unverified" &&
            !std::get<bool>(policy.at("seek_replay_verified").value) &&
            std::get<bool>(policy.at("saved_render_eligible").value) &&
            policy.at("implementation_binding").null(),"same-ID foreign implementation inherited a classification");
  }
}
}
int main() {
  try {
    const std::string archive(64,'a');
    Json provenance=Json::Object{{"source",Json::Object{{"revision","72dabf9034afa956cd7403cc8aca3bb9fcab7e11"},
      {"sha256","e7f826476784d0d8f64d6f55bfc3fec6583f7a2f868db5beda0e1f6b616e6b00"}}},
      {"sdk",Json::Object{{"version","v4.0.0"},{"target","x86_64-linux-musl"},
      {"sha256","53d059be3b7ade7411c402fc57319400971490b4d4bc9b433a6f52e059c111ac"}}},
      {"bundle_profile","all"},{"cairo",true},{"files",Json::Object{{"lib/libfrei0r-bundle-static.a",archive}}}};
    const Json manifest=Json::Object{{"target","x86_64-linux-musl"},{"version","3.8.0"}};
    const auto binding=detail::evaluation_binding(provenance,manifest,archive);
    require(!binding.null(),"matching portable identity rejected");
    unknown(detail::evaluation_binding(nullptr,manifest,archive));
    unknown(detail::evaluation_binding(provenance,nullptr,archive));
    unknown(detail::evaluation_binding(provenance,manifest,std::string(64,'b')));
    for(auto section:{"source","sdk","files"}) {
      auto changed=provenance;std::get<Json::Object>(changed.value)[section]=nullptr;
      unknown(detail::evaluation_binding(changed,manifest,archive));
    }
    for(auto key:{"revision","sha256"}) {
      auto changed=provenance;
      auto &source=std::get<Json::Object>(std::get<Json::Object>(changed.value).at("source").value);
      source[key]="different";
      unknown(detail::evaluation_binding(changed,manifest,archive));
    }
    auto changed=provenance;std::get<Json::Object>(changed.value)["bundle_profile"]="custom";
    unknown(detail::evaluation_binding(changed,manifest,archive));
    for(const char *id:{"filmgrain","glitch0r","rgbnoise","cluster","gateweave","tehroxx0r","water","partik0l","nervous","delaygrab"}) {
      const auto policy=detail::evaluation_policy(id,binding);
      require(std::get<std::string>(policy.at("repeatability").value)=="not-reproducible" &&
              !std::get<bool>(policy.at("saved_render_eligible").value) && !policy.at("limitation").null(),"confirmed nonreproducible implementation advertised for saved rendering");
    }
    const auto ntsc=detail::evaluation_policy("ntsc",binding);
    require(std::get<std::string>(ntsc.at("repeatability").value)=="unverified" &&
            std::get<bool>(ntsc.at("saved_render_eligible").value),"inactive VHS-only rand calls disqualified standard NTSC");
    std::cout<<"PASS 9 foreign identity cases preserve unknown same-ID behavior; 10 confirmed limitations and inactive NTSC branch\n";
    return 0;
  } catch(const std::exception &error) {std::cerr<<error.what()<<'\n';return 1;}
}
