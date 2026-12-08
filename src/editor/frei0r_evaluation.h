#ifndef FREEJ_EDITOR_FREI0R_EVALUATION_H
#define FREEJ_EDITOR_FREI0R_EVALUATION_H
#include "json.h"
#include <algorithm>

namespace freej_edit::detail {
// Source-reviewed assumptions for the locked portable all implementation.
// A matching plugin ID, version or self-reported display name is insufficient.
inline Json evaluation_binding(const Json &provenance,const Json &manifest,const std::string &archive) {
  auto equal=[](const Json &value,const char *key,const char *expected) {
    if(!value.has(key)) return false;
    auto text=std::get_if<std::string>(&value.at(key).value);
    return text && *text==expected;
  };
  if(archive.size()!=64 || !std::all_of(archive.begin(),archive.end(),[](char c){return (c>='0' && c<='9') || (c>='a' && c<='f');}) ||
      !provenance.has("source") || !provenance.has("sdk") || !provenance.has("files")) return nullptr;
  const auto &source=provenance.at("source"),&sdk=provenance.at("sdk");
  const auto &files=provenance.at("files");
  if(!equal(source,"revision","72dabf9034afa956cd7403cc8aca3bb9fcab7e11") ||
      !equal(source,"sha256","e7f826476784d0d8f64d6f55bfc3fec6583f7a2f868db5beda0e1f6b616e6b00") ||
      !equal(provenance,"bundle_profile","all") || !provenance.has("cairo") ||
      !std::get_if<bool>(&provenance.at("cairo").value) || !std::get<bool>(provenance.at("cairo").value) ||
      !equal(sdk,"version","v4.0.0") || !equal(sdk,"target","x86_64-linux-musl") ||
      !equal(sdk,"sha256","53d059be3b7ade7411c402fc57319400971490b4d4bc9b433a6f52e059c111ac") ||
      !equal(manifest,"target","x86_64-linux-musl") || !equal(manifest,"version","3.8.0") ||
      !equal(files,"lib/libfrei0r-bundle-static.a",archive.c_str())) return nullptr;
  return Json::Object{{"source_revision",source.at("revision")},{"source_sha256",source.at("sha256")},
    {"archive_sha256",archive},{"target",sdk.at("target")},{"profile","all"}};
}

inline Json evaluation_policy(const std::string &id,const Json &binding) {
  bool verified=false,temporal=false;
  const char *reason=nullptr;
  if(!binding.null()) {
    verified=id=="brightness" || id=="invert0r" || id=="onecol0r" ||
             id=="sleid0r_wipe-left" || id=="RGB" || id=="colortap";
    temporal=id=="delay0r";
    if(id=="filmgrain") reason="frame path consumes process-global libc rand state";
    if(id=="glitch0r") reason="global PRNG is seeded from wall clock during plugin initialization";
    if(id=="rgbnoise") reason="first-frame Gaussian table and later range selection consume process-global libc rand state";
    if(id=="cluster") reason="construction chooses cluster positions and colors from process-global libc rand state";
    if(id=="gateweave") reason="construction and frame updates consume process-global libc rand state";
    if(id=="tehroxx0r") reason="reachable time-stack frame branch chooses positions from process-global libc rand state";
    if(id=="water") reason="construction seeds a per-instance PRNG from wall clock and uses it for initial angles and frame perturbations";
    if(id=="partik0l") reason="construction seeds a per-instance PRNG from wall clock and derives the rendered blossom geometry from it";
    if(id=="nervous") reason="frame path reads a per-instance PRNG seed that its constructor does not initialize";
    if(id=="delaygrab") reason="initial malloc history slots can be read before being populated; the fixed ring mode does not use its random mode";
  }
  const bool repeatable=verified || temporal;
  return Json::Object{{"state",verified ? "stateless":temporal ? "stateful":reason ? "external-or-uninitialized-state":"unclassified"},
    {"repeatability",repeatable ? "verified":reason ? "not-reproducible":"unverified"},
    {"seek_replay_verified",repeatable},{"saved_render_eligible",!reason},{"implementation_binding",binding},
    {"reset","reconstruct instance, preserve cached controls; reset does not render a frame"},
    {"seek","reconstruct at the stable origin, then replay every input and automated control at the output cadence from frame zero"},
    {"limitation",repeatable ? Json():reason ? Json(std::string("pinned implementation: ")+reason+"; instance reset cannot guarantee reproducible saved renders"):
      Json("state/determinism is unverified for this implementation; reset/replay does not guarantee byte-identical saved renders")}};
}
}
#endif
