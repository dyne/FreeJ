#include "cue_bindings.h"
#include "geometry_cue.h"
#include "../rgba_pixels.h"
#include <layout_fit.h>
#include <algorithm>
#include <cstring>

namespace freej_edit {
namespace {
constexpr std::int64_t path_reveal_version=1;

[[noreturn]] void bad(const std::string &message) {
  throw Error("invalid_geometry_cue", "/geometry_cues", message);
}
void fields(const Json &v, std::initializer_list<const char *> keys) {
  const auto *obj=std::get_if<Json::Object>(&v.value);
  if (!obj || obj->size()!=keys.size()) bad("expected exact geometry cue binding fields");
  for (auto key:keys) if (!obj->count(key)) bad(std::string("missing field: ")+key);
}
std::string text(const Json &v) {
  const auto *s=std::get_if<std::string>(&v.value);
  if (!s || s->empty() || s->find('\0')!=std::string::npos) bad("expected a nonempty string without NUL");
  return *s;
}
std::int64_t integer(const Json &v, std::int64_t low, std::int64_t high) {
  const auto *i=std::get_if<std::int64_t>(&v.value);
  if (!i || *i<low || *i>high) bad("integer outside geometry cue bounds");
  return *i;
}
Rational cue_time(const Json &v, std::int64_t min_num) {
  fields(v,{"num","den"});
  return {integer(v.at("num"),min_num,INT64_MAX),integer(v.at("den"),1,INT64_MAX)};
}

Rational load_file_binding(GeometryCueBinding &b, const Json &entry, const std::filesystem::path &directory) {
  b.path=text(entry.at("path"));
  const std::filesystem::path relative(b.path);
  if (relative.is_absolute() || relative.generic_string()!=b.path) bad("expected canonical project-relative cue path");
  for (const auto &part:relative) if (part=="." || part==".." || part.empty()) bad("cue path contains a dot or empty component");
  const auto path=directory/relative;
  if (std::filesystem::weakly_canonical(path)!=path) bad("cue path may not traverse symlinks");
  b.input=std::make_shared<ReviewInput>(path);
  b.cue=std::make_shared<GeometryCue>(load_geometry_cue(b.input->opened_path(),text(entry.at("sha256"))));
  b.input->verify();
  fields(entry.at("range"),{"start","end"});
  b.first=integer(entry.at("range").at("start"),0,b.cue->frames()-1);
  b.end=integer(entry.at("range").at("end"),b.first+1,b.cue->frames());
  b.cadence=cue_time(b.cue->document.at("cadence"),1);
  if (text(entry.at("fit"))!="fit") bad("supported cue placement is fit");
  const auto *layers=std::get_if<Json::Array>(&entry.at("layers").value);
  if (!layers || layers->empty() || layers->size()>b.cue->layers()) bad("expected selected cue layer indices");
  for (const auto &layer:*layers) {
    const auto n=integer(layer,0,b.cue->layers()-1);
    if (!b.layers.empty() && std::size_t(n)<=b.layers.back()) bad("select unique cue layers in saved order");
    b.layers.push_back(n);
  }
  return b.at+Rational(b.end-b.first)*Rational(b.cadence.den,b.cadence.num);
}
}

std::optional<std::int64_t> GeometryCueBinding::frame_at(Rational time) const {
  if (time<at) return {};
  const auto offset=(time-at)*cadence;
  auto frame=first+offset.num/offset.den;
  if (frame>=end) return {};
  return frame;
}

std::optional<double> GeometryCueBinding::progress_at(Rational time) const {
  if (time<at) return {};
  if (!(time<reveal_finish)) return 1.0;
  // The difference may have a denominator too wide for a stored Rational.
  const auto elapsed_num=__int128(time.num)*at.den-__int128(at.num)*time.den;
  const auto elapsed_den=__int128(time.den)*at.den;
  return std::clamp((double(elapsed_num)/double(elapsed_den)) /
      (double(reveal_duration.num)/reveal_duration.den),0.0,1.0);
}

void load_geometry_cues(Project &p, std::set<std::string> &ids,bool infer_duration) {
  if (!p.document.has("geometry_cues")) return;
  const auto *entries=std::get_if<Json::Array>(&p.document.at("geometry_cues").value);
  if (!entries || entries->size()>16) bad("expected at most 16 geometry cue bindings");
  std::size_t bytes=0;
  for (const auto &entry:*entries) {
    const bool reveal=entry.has("reveal");
    if (reveal) {
      fields(entry,{"id","version","at","duration","reveal"});
      if (integer(entry.at("version"),1,INT64_MAX)!=path_reveal_version)
        bad("unsupported path reveal version");
    } else {
      fields(entry,{"id","path","sha256","at","range","layers","fit"});
    }
    GeometryCueBinding b;
    b.id=text(entry.at("id"));
    if (!ids.insert(b.id).second) bad("IDs must be globally unique");
    b.at=cue_time(entry.at("at"),0);
    Rational finish;
    if (reveal) {
      b.reveal_duration=cue_time(entry.at("duration"),1);
      b.reveal_finish=b.at+b.reveal_duration;
      finish=b.reveal_finish;
      b.cue=std::make_shared<GeometryCue>(parse_path_reveal(entry.at("reveal")));
      b.layers={0};
    } else {
      finish=load_file_binding(b,entry,p.project_path.parent_path());
    }
    bytes+=b.cue->document.dump().size();
    if (bytes>16*1024*1024) bad("bound cues exceed 16 MiB");
    if (!infer_duration && p.finish<finish)
      bad("cue interval must fit inside the sequence duration");
    if (infer_duration && p.finish<finish) p.finish=finish;
    p.geometry_cues.push_back(std::move(b));
  }
}

Json geometry_cue_report(const Project &p, std::optional<Rational> time) {
  Json::Array entries;
  for (const auto &b:p.geometry_cues) {
    if (const auto &reveal=b.cue->reveal) {
      const auto progress=time ? b.progress_at(*time) : std::optional<double>();
      if (time && !progress) continue;
      Json::Object entry{{"id",b.id},{"type","path_reveal"},{"version",path_reveal_version},{"path_id",reveal->name},
          {"at",b.at.json()},{"duration",b.reveal_duration.json()},{"sha256",b.cue->digest}};
      if (progress) {
        const auto tip=reveal->path.sample(*progress).point;
        entry.emplace("progress",*progress);
        entry.emplace("endpoint",Json::Object{{"x",tip.x},{"y",tip.y}});
      }
      entries.emplace_back(std::move(entry));
      continue;
    }
    const auto frame=time ? b.frame_at(*time) : std::optional<std::int64_t>();
    if (time && !frame) continue;
    Json::Object entry{{"id",b.id},{"path",b.path},{"sha256",b.cue->digest},
        {"at",b.at.json()},{"range",Json::Object{{"start",b.first},{"end",b.end}}},
        {"cadence",b.cadence.json()}};
    Json::Array layers;
    for (auto layer:b.layers) layers.emplace_back(std::int64_t(layer));
    entry["layers"]=std::move(layers);
    if (frame) entry.emplace("frame",*frame);
    entries.emplace_back(std::move(entry));
  }
  return entries;
}

void check_geometry_cue_inputs(const Project &p) {
  for (const auto &binding:p.geometry_cues)
    if (binding.input && digest_file(p.project_path.parent_path()/binding.path)!=binding.cue->digest)
      throw Error("media_error","/geometry_cues","geometry cue changed during delivery or preview");
}

void paint_geometry_cues(const Project &p, const SequenceLayout &layout,
    freej_engine::Frame &frame, Rational time, const std::function<void()> &check, bool transparent) {
  using Surface=std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)>;
  for (const auto &b:p.geometry_cues) {
    const auto &cue=*b.cue;
    const auto progress=cue.reveal ? b.progress_at(time) : std::optional<double>();
    const auto index=cue.reveal ? std::optional<std::int64_t>() : b.frame_at(time);
    if (!index && !progress) continue;
    if (check) check();
    Surface surface(SDL_CreateSurface(cue.width,cue.height,SDL_PIXELFORMAT_ARGB8888),SDL_DestroySurface);
    if (!surface) throw Error("unavailable_capability","/geometry_cues","could not allocate cue canvas");
    SDL_Rect destination{0,0,layout.width,layout.height};
    contain_layout_rect(destination,cue.width,cue.height);
    for (auto layer:b.layers) {
#ifdef WITH_CAIRO
      if (cue.kind == CueKind::vector) {
        std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)> canvas(
            cairo_image_surface_create_for_data(static_cast<unsigned char *>(surface->pixels),
                CAIRO_FORMAT_ARGB32, cue.width, cue.height, surface->pitch), cairo_surface_destroy);
        VectorPainter painter(canvas.get());
        if (!cue.paint_vector(*index, layer, painter, check))
          throw Error("media_error","/geometry_cues","could not rasterize vector cue");
        cairo_surface_flush(canvas.get());
        for (int y=0;y<cue.height;++y) {
          if (check && y%64==0) check();
          auto *row=static_cast<unsigned char *>(surface->pixels)+std::size_t(y)*surface->pitch;
          vector_pixels_straight(reinterpret_cast<uint32_t *>(row),cue.width);
        }
        if (!transparent) {
          Surface output(SDL_CreateSurfaceFrom(layout.width,layout.height,SDL_PIXELFORMAT_ARGB8888,
              frame.pixels.data(),layout.width*int(sizeof(uint32_t))),SDL_DestroySurface);
          const bool same_size=destination.w==cue.width && destination.h==cue.height;
          if (!output || !SDL_SetSurfaceBlendMode(surface.get(),SDL_BLENDMODE_BLEND) ||
              !(same_size ? SDL_BlitSurface(surface.get(),nullptr,output.get(),&destination) :
                  SDL_BlitSurfaceScaled(surface.get(),nullptr,output.get(),&destination,SDL_SCALEMODE_NEAREST)))
            throw Error("media_error","/geometry_cues","could not composite vector cue");
          continue;
        }
      } else
#endif
      {
        const auto drawing=progress ? cue.reveal->drawing(*progress) : cue.drawing(*index,layer);
        if (!drawing.paint(surface.get()))
          throw Error("media_error","/geometry_cues","could not rasterize geometry cue");
      }
      for (int y=0;y<destination.h;++y) {
        if (check && y%64==0) check();
        const int sy=std::min(cue.height-1,int((std::int64_t(2*y+1)*cue.height)/(2*destination.h)));
        const auto *row=static_cast<const std::uint8_t *>(surface->pixels)+std::size_t(sy)*surface->pitch;
        for (int x=0;x<destination.w;++x) {
          const int sx=std::min(cue.width-1,int((std::int64_t(2*x+1)*cue.width)/(2*destination.w)));
          std::uint32_t ink;
          std::memcpy(&ink,row+sx*4,4);
          const auto alpha=ink>>24;
          auto &pixel=frame.pixels[std::size_t(y+destination.y)*layout.width+x+destination.x];
          if (transparent) {
            freej_pixels::straight_over(pixel,ink);
            continue;
          }
          std::uint32_t result=0xff000000;
          for (int shift:{0,8,16})
            result|=((((ink>>shift)&255)*alpha+((pixel>>shift)&255)*(255-alpha)+127)/255)<<shift;
          pixel=result;
        }
      }
    }
  }
}
}
