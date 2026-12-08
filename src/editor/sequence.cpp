#include "render.h"
#include "mix.h"
#include "analysis.h"
#include "layout.h"
#include "cue_bindings.h"
#include <layout_fit.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <set>
extern "C" {
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

namespace freej_edit {
namespace {
[[noreturn]] void bad(const std::string &field,const std::string &message) {
  throw Error("invalid_request",field,message);
}
void fields(const Json &v,const std::string &path,std::initializer_list<const char *> keys,
    std::initializer_list<const char *> optional={}) {
  const auto *obj=std::get_if<Json::Object>(&v.value);
  if (!obj) bad(path,"expected an object");
  for (const auto &[k,value]:*obj) {
    (void)value;
    const auto matches=[&](const char *key){return k==key;};
    if (std::none_of(keys.begin(),keys.end(),matches) && std::none_of(optional.begin(),optional.end(),matches))
      bad(path+"/"+k,"unknown field");
  }
  for (const auto *key:keys) if (!v.has(key)) bad(path+"/"+key,"required field is missing");
}
std::string str(const Json &v,const std::string &path) {
  const auto *s=std::get_if<std::string>(&v.value);
  if (!s || s->empty() || s->find('\0')!=std::string::npos) bad(path,"expected a nonempty string without NUL");
  return *s;
}
std::int64_t num(const Json &v,const std::string &path,std::int64_t low=0,std::int64_t high=INT64_MAX) {
  const auto *n=std::get_if<std::int64_t>(&v.value);
  if (!n || *n<low || high<*n) bad(path,"integer outside permitted range");
  return *n;
}
Rational time(const Json &v,const std::string &path) {
  fields(v,path,{"num","den"});
  return {num(v.at("num"),path+"/num",-INT64_MAX),num(v.at("den"),path+"/den",1)};
}
const Json::Array &array(const Json &v,const std::string &path) {
  const auto *a=std::get_if<Json::Array>(&v.value);
  if (!a || a->empty() || a->size()>4096) bad(path,"expected 1..4096 entries");
  return *a;
}
double real(Rational t) { return double(t.num)/t.den; }
Rational duration(const SequenceClip &c) { return c.end-c.begin; }

void load_subtitles(Project &p,const std::map<std::string,MediaInfo> &assets,std::set<std::string> &ids) {
  if (!p.document.has("subtitle_attachments")) return;
  const auto *entries=std::get_if<Json::Array>(&p.document.at("subtitle_attachments").value);
  if (!entries || entries->size()>64) bad("/subtitle_attachments","expected at most 64 attachments");
  std::set<std::pair<std::string,int>> bindings;
  for (std::size_t i=0;i<entries->size();++i) {
    const auto &entry=(*entries)[i];
    const auto field="/subtitle_attachments/"+std::to_string(i);
    fields(entry,field,{"id","asset","stream","path","sha256","source_time_base"},{"caption_overrides"});
    SubtitleAttachment subtitle;
    subtitle.id=str(entry.at("id"),field+"/id");
    if (!ids.insert(subtitle.id).second) bad(field+"/id","IDs must be globally unique");
    subtitle.asset=str(entry.at("asset"),field+"/asset");
    const auto asset=assets.find(subtitle.asset);
    if (asset==assets.end()) bad(field+"/asset","unknown asset ID");
    subtitle.stream=num(entry.at("stream"),field+"/stream",0,INT_MAX);
    const auto &media=asset->second;
    if (std::size_t(subtitle.stream)>=media.streams.size() ||
        str(media.streams[subtitle.stream].at("type"),field+"/stream")!="video")
      bad(field+"/stream","expected a video stream of the bound asset");
    if (!bindings.emplace(subtitle.asset,subtitle.stream).second) bad(field+"/stream","duplicate subtitle binding");
    subtitle.source_digest=media.digest;
    subtitle.path=str(entry.at("path"),field+"/path");
    if (std::filesystem::path(subtitle.path).is_absolute()) bad(field+"/path","expected project-relative path");
    if (!(time(entry.at("source_time_base"),field+"/source_time_base")==srt_time_base))
      bad(field+"/source_time_base","SRT time base must be 1/1000 seconds");
    const auto digest=str(entry.at("sha256"),field+"/sha256");
    if (digest.size()!=64 || digest.find_first_not_of("0123456789abcdef")!=std::string::npos)
      bad(field+"/sha256","expected lowercase SHA-256");
    subtitle.srt=read_srt(p.project_path.parent_path()/subtitle.path,field+"/path");
    if (subtitle.srt.digest!=digest)
      throw Error("subtitle_digest_mismatch",field+"/sha256","SRT bytes do not match pinned digest; restore the pinned file or review the reimport");
    if (entry.has("caption_overrides")) {
      const auto overrides_field=field+"/caption_overrides";
      const auto *overrides=std::get_if<Json::Object>(&entry.at("caption_overrides").value);
      if (!overrides || overrides->size()>srt_cue_limit)
        bad(overrides_field,"expected an object with at most "+std::to_string(srt_cue_limit)+" cue IDs");
      for (const auto &[id,edit]:*overrides) {
        const auto edit_field=overrides_field+"/"+id;
        fields(edit,edit_field,{"sha256","text","hidden"});
        if (str(edit.at("sha256"),edit_field+"/sha256")!=digest)
          throw Error("subtitle_digest_mismatch",edit_field+"/sha256","caption edit belongs to an earlier SRT; restore that SRT or review the cue IDs before reapplying");
        if (std::none_of(subtitle.srt.cues.begin(),subtitle.srt.cues.end(),[&](const auto &cue){return cue.id==id;}))
          bad(edit_field,"unknown cue ID; inspect the pinned SRT with edit import-srt");
        const auto *hidden=std::get_if<bool>(&edit.at("hidden").value);
        if (!hidden) bad(edit_field+"/hidden","expected a boolean");
        CaptionOverride change{std::nullopt,*hidden};
        if (!edit.at("text").null()) {
          change.text=str(edit.at("text"),edit_field+"/text");
          if (change.text->size()>16384) throw Error("text_overflow",edit_field+"/text","caption exceeds 16384 UTF-8 bytes");
        }
        if (!change.text && !change.hidden) bad(edit_field,"omit an unedited cue from caption_overrides");
        subtitle.caption_overrides.emplace(id,std::move(change));
      }
    }
    p.subtitles.push_back(std::move(subtitle));
  }
}

Json subtitle_report(const Project &p) {
  Json::Array entries;
  for (const auto &subtitle:p.subtitles) {
    Json::Array cues;
    for (const auto &cue:subtitle.srt.cues) cues.push_back(cue.json());
    Json::Object edits;
    for (const auto &[id,edit]:subtitle.caption_overrides)
      edits.emplace(id,Json::Object{{"text",edit.text ? Json(*edit.text) : Json()},{"hidden",edit.hidden}});
    Json::Object report{{"id",subtitle.id},{"path",subtitle.path},{"sha256",subtitle.srt.digest},
        {"source",subtitle.source_json()},{"source_time_base",srt_time_base.json()},{"cues",std::move(cues)}};
    if (!edits.empty()) report.emplace("caption_overrides",std::move(edits));
    entries.emplace_back(std::move(report));
  }
  return entries;
}

Rational weight(const SequenceClip &c,Rational t) {
  if (!c.active_at(t)) return {};
  auto elapsed=t-c.at,remaining=c.at+duration(c)-t;
  Rational value(1);
  if (Rational()<c.fade_in && elapsed<c.fade_in)
    value=elapsed*Rational(c.fade_in.den,c.fade_in.num);
  if (Rational()<c.fade_out && remaining<c.fade_out)
    value=std::min(value,remaining*Rational(c.fade_out.den,c.fade_out.num));
  return value;
}
std::int64_t frame_at(const SequenceClip &c,Rational output) {
  auto source=c.source_time(output);
  auto it=std::upper_bound(c.frames.begin(),c.frames.end(),source,
      [](Rational t,const FrameStamp &f){return t<f.begin;});
  if (it==c.frames.begin() || !(source<(it-1)->end)) bad("/frame","source has a displayed picture gap");
  return (it-1)-c.frames.begin();
}
Json identity(const SequenceClip &c) {
  return Json::Object{{"clip",c.id},{"asset",c.asset},{"track",c.track},{"kind",c.kind},
      {"stream",c.stream},{"path",c.source.path.string()},{"sha256",c.source.digest}};
}
Json handles(const SequenceClip &c) {
  if (c.kind=="video") return Json::Object{{"before",(c.begin-c.frames.front().begin).json()},
      {"after",(c.frames.back().end-c.end).json()}, {"selected_begin",c.begin.json()},{"selected_end",c.end.json()}};
  return Json::Object{{"selected_begin",c.begin.json()},{"selected_end",c.end.json()},
      {"before",(c.begin-c.available_begin).json()},{"after",(c.available_end-c.end).json()}};
}

std::shared_ptr<const SequenceScene> prepare_layout_scene(const Project &p,const SequenceLayout &view,
    const Json &value,const std::string &field) {
  const auto relative=std::filesystem::path(str(value,field));
  if (relative.is_absolute()) bad(field,"expected project-relative path");
  const auto path=p.project_path.parent_path()/relative;
  try {
    auto scene=std::make_shared<SequenceScene>();
    // Delivery identities must describe the bytes consumed by the rasterizer,
    // even for ordinary file commands that do not watch their media sources.
    auto file=std::make_shared<ReviewInput>(path);
    const auto opened=file->opened_path();
    scene->review_inputs.emplace("scene",std::move(file));
    const auto doc=read_project_document(opened);
    if (num(doc.at("width"),"/width",1,4096)!=view.width ||
        num(doc.at("height"),"/height",1,4096)!=view.height)
      bad("/canvas","scene size must match the sequence canvas");
    auto layout=shape_layout(doc,path.parent_path(),true,&scene->review_inputs);
    const auto &surface=*layout.surface;
    scene->boxes=layout.report.at("boxes");
    scene->inputs=std::move(layout.assets);
    scene->inputs.push_back(path);
    scene->artwork.resize(std::size_t(surface.w)*surface.h);
    for (int y=0;y<surface.h;++y) {
      // SDL_PIXELFORMAT_RGBA32 is a byte order. Timeline pixels are 0xAARRGGBB.
      const auto *rgba=static_cast<const std::uint8_t *>(surface.pixels)+std::size_t(y)*surface.pitch;
      auto *out=scene->artwork.data()+std::size_t(y)*surface.w;
      for (int x=0;x<surface.w;++x,rgba+=4) {
        const auto channel=[&](int i) { return std::uint32_t((rgba[i]*rgba[3]+127)/255); };
        out[x]=0xff000000u|(channel(0)<<16)|(channel(1)<<8)|channel(2);
      }
    }
    return scene;
  } catch (const Error &e) {
    bad(field,"scene "+e.field+": "+e.message);
  }
}

SequenceBox resolve_box(const SequenceLayout &layout,const Json &value,const std::string &field) {
  auto name=str(value,field);
  if (!layout.scene) bad(field,"named box requires a layout_scene");
  const auto &boxes=layout.scene->boxes;
  if (!boxes.has(name)) bad(field,"unknown named box: "+name);
  const auto &box=boxes.at(name);
  const auto coordinate=[&](const char *key) { return std::get<double>(box.at(key).value); };
  const double x=coordinate("x"), y=coordinate("y");
  const double width=coordinate("width"), height=coordinate("height");
  if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) || !std::isfinite(height) ||
      x<0 || y<0 || width<=0 || height<=0 || x+width>layout.width || y+height>layout.height)
    bad(field,"named box must have positive bounds within the sequence canvas: "+name);
  const auto raster=round_layout_edges(x,y,width,height);
  if (raster.w<=0 || raster.h<=0)
    bad(field,"named box must have positive bounds within the sequence canvas: "+name);
  return {std::move(name),x,y,width,height};
}

void load_layout_subtitles(const Project &p,SequenceLayout &layout,const Json &entry,const std::string &field) {
  if (!entry.has("subtitle_style")) return;
  const auto &style=entry.at("subtitle_style");
  const auto slot=field+"/subtitle_style";
  fields(style,slot,{"visible"},{"box","role"});
  const auto *visible=std::get_if<bool>(&style.at("visible").value);
  if (!visible) bad(slot+"/visible","expected a boolean");
  if (!*visible) {
    if (style.has("box") || style.has("role")) bad(slot,"a hidden subtitle style has no box or role");
    return;
  }
  fields(style,slot,{"visible","box","role"});
  auto box=resolve_box(layout,style.at("box"),slot+"/box");
  const auto role=str(style.at("role"),slot+"/role");
  load_subtitle_style(p,layout,std::move(box),role,slot);
}

Json destination_report(const SequenceLayout &layout,const VideoPlacement &placement) {
  const auto &box=placement.box;
  if (box) return Json::Object{{"box",box->name},{"x",box->x},{"y",box->y},{"width",box->width},{"height",box->height}};
  return Json::Object{{"box",nullptr},{"x",0},{"y",0},{"width",layout.width},{"height",layout.height}};
}

bool lanczos_sampling(const Json &value,const std::string &field) {
  const auto sampling=str(value,field);
  if (sampling!="nearest" && sampling!="lanczos") bad(field,"expected nearest or lanczos");
  return sampling=="lanczos";
}

SequenceLayout load_layout(const Project &p,const Json &doc,const std::string &field) {
  SequenceLayout layout;
  const auto &canvas=doc.at("canvas");
  fields(canvas,field+"/canvas",{"width","height"});
  layout.width=num(canvas.at("width"),field+"/canvas/width",1,16384);
  layout.height=num(canvas.at("height"),field+"/canvas/height",1,16384);
  if (doc.has("layout_scene"))
    layout.scene=prepare_layout_scene(p,layout,doc.at("layout_scene"),field+"/layout_scene");
  return layout;
}

void load_named_layouts(Project &p) {
  const auto &doc=p.document;
  const auto default_id=str(doc.at("default_layout"),"/default_layout");
  const auto *list=std::get_if<Json::Array>(&doc.at("layouts").value);
  if (!list || list->empty() || list->size()>8) bad("/layouts","expected 1..8 layouts");
  std::set<std::string> ids;
  std::map<std::string,std::string> clip_kinds;
  for (const auto &clip:p.clips) clip_kinds.emplace(clip.id,clip.kind);
  std::size_t title_pixels=0,artwork_pixels=0;
  for (std::size_t n=0;n<list->size();++n) {
    const auto &entry=(*list)[n];
    const auto field="/layouts/"+std::to_string(n);
    fields(entry,field,{"id","canvas"},{"layout_scene","clip_placements","title_placements","subtitle_style"});
    auto id=str(entry.at("id"),field+"/id");
    if (!ids.insert(id).second) bad(field+"/id","duplicate layout ID");
    if (id==default_id) p.default_layout=n;
    auto layout=load_layout(p,entry,field);
    layout.id=std::move(id);
    if (layout.scene) artwork_pixels+=layout.scene->artwork.size();
    if (artwork_pixels>32*1024*1024) bad(field+"/layout_scene","project layout artwork exceeds 32 megapixels");
    if (entry.has("clip_placements")) {
      const auto &placements=entry.at("clip_placements");
      const auto *entries=std::get_if<Json::Array>(&placements.value);
      if (!entries || entries->size()>4096) bad(field+"/clip_placements","expected at most 4096 entries");
      for (std::size_t i=0;i<entries->size();++i) {
        const auto &value=(*entries)[i];
        const auto slot=field+"/clip_placements/"+std::to_string(i);
        fields(value,slot,{"clip"},{"box","sampling"});
        const auto clip_id=str(value.at("clip"),slot+"/clip");
        const auto clip=clip_kinds.find(clip_id);
        if (clip==clip_kinds.end() || clip->second!="video") bad(slot+"/clip","expected a known video clip ID");
        auto [placement,inserted]=layout.placements.try_emplace(clip_id);
        if (!inserted) bad(slot+"/clip","duplicate clip placement");
        if (!value.has("box") && !value.has("sampling")) bad(slot,"expected box or sampling");
        if (value.has("box")) placement->second.box=resolve_box(layout,value.at("box"),slot+"/box");
        if (value.has("sampling"))
          placement->second.lanczos=lanczos_sampling(value.at("sampling"),slot+"/sampling");
      }
    }
    load_titles(p,layout,entry.has("title_placements") ? &entry.at("title_placements") : nullptr,
        field+"/title_placements",title_pixels);
    load_layout_subtitles(p,layout,entry,field);
    p.layouts.push_back(std::move(layout));
  }
  if (!ids.contains(default_id)) bad("/default_layout","unknown layout ID");
}

void blend_rgb(std::uint32_t &pixel,const std::uint8_t *rgb,Rational alpha) {
  if (alpha.num==alpha.den) {
    pixel=0xff000000u|(std::uint32_t(rgb[0])<<16)|(std::uint32_t(rgb[1])<<8)|rgb[2];
    return;
  }
  std::uint32_t value=0xff000000u;
  for (int component=0;component<3;++component) {
    int shift=16-component*8;
    // Exact rational alpha, nearest integer with half rounded upward.
    __int128 mixed=__int128(rgb[component])*alpha.num+
        __int128((pixel>>shift)&255)*(alpha.den-alpha.num);
    value|=std::uint32_t((mixed+alpha.den/2)/alpha.den)<<shift;
  }
  pixel=value;
}

const std::uint8_t *oriented_pixel(const VideoPicture &pic,const SequenceClip &c,int x,int y) {
  int sx=x, sy=y;
  if (c.rotation==90) { sx=c.crop_width-1-y; sy=x; }
  if (c.rotation==180) { sx=c.crop_width-1-x; sy=c.crop_height-1-y; }
  if (c.rotation==270) { sx=y; sy=c.crop_height-1-x; }
  return pic.rgb.data()+(std::size_t(c.crop_y+sy)*pic.width+c.crop_x+sx)*3;
}

struct PackedRgb {
  std::vector<std::uint8_t> bytes;
  int pitch=0;
  PackedRgb()=default;
  PackedRgb(int width,int height)
    // Leave SIMD padding at the end of each scanline.
    : bytes(std::size_t(width*3+64)*height),pitch(width*3+64) {}
};

using Scaler=std::unique_ptr<SwsContext,decltype(&sws_freeContext)>;

PackedRgb scale_lanczos(Scaler &scaler,const VideoPicture &pic,const SequenceClip &c,
    SDL_Rect source,SDL_Rect destination,const std::function<void()> &check) {
  PackedRgb input(source.w,source.h), output(destination.w,destination.h);
  for (int y=0;y<source.h;++y) {
    if (check && y%64==0) check();
    auto *row=input.bytes.data()+std::size_t(y)*input.pitch;
    for (int x=0;x<source.w;++x)
      std::memcpy(row+x*3,oriented_pixel(pic,c,source.x+x,source.y+y),3);
  }
  scaler.reset(sws_getCachedContext(scaler.release(),source.w,source.h,AV_PIX_FMT_RGB24,
      destination.w,destination.h,AV_PIX_FMT_RGB24,SWS_LANCZOS|SWS_BITEXACT,nullptr,nullptr,nullptr));
  if (!scaler) throw Error("unavailable_capability","/canvas","Lanczos scaling is unavailable for this picture geometry");
  const std::uint8_t *src[]={input.bytes.data(),nullptr,nullptr,nullptr};
  std::uint8_t *dst[]={output.bytes.data(),nullptr,nullptr,nullptr};
  const int src_pitch[]={input.pitch,0,0,0}, dst_pitch[]={output.pitch,0,0,0};
  if (sws_scale(scaler.get(),src,src_pitch,0,source.h,dst,dst_pitch)!=destination.h)
    throw Error("media_error","/canvas","Lanczos scaling did not produce a complete picture");
  if (check) check();
  return output;
}

class SequenceSource final : public freej_engine::CompositionSource {
public:
  SequenceSource(const Project &p,const SequenceLayout &layout,bool delivery_color,bool include_audio)
    :p_(p),layout_(layout),pictures_(p.clips.size()),indices_(p.clips.size(),-1),readers_(p.clips.size()),
      delivery_color_(delivery_color) {
    if (include_audio && p.audio_channels) mix_.emplace(p);
  }
  freej_engine::SourceSnapshot resolve(const freej_engine::CompositionRequest &r) override { return {r.frame,r.begin,{}}; }
  freej_engine::FrameLease prepare(const freej_engine::CompositionRequest &r,const freej_engine::SourceSnapshot &) override {
    return picture(r,{});
  }
  freej_engine::FrameLease prepare(const freej_engine::CompositionRequest &r,const freej_engine::SourceSnapshot &,
      const freej_engine::Preparation &control) override {
    return picture(r,[&]{control.checkpoint();});
  }
  freej_engine::PreparedAudio audio(const freej_engine::CompositionRequest &r,const freej_engine::SourceSnapshot &,
      const freej_engine::Preparation &control) override {
    freej_engine::PreparedAudio result;
    if (!mix_) return result;
    result.channels=p_.audio_channels;
    auto count=r.end_sample-r.first_sample;
    if (std::uint64_t(count)>std::numeric_limits<std::size_t>::max()/result.channels)
      throw Error("unavailable_capability","/audio","PCM span exceeds addressable storage");
    control.checkpoint();
    result.samples=mix_->read("master",r.first_sample,r.end_sample,[&]{control.checkpoint();});
    control.checkpoint();
    return result;
  }
private:
  void paint_fitted(freej_engine::Frame &frame,const VideoPicture &pic,const SequenceClip &c,
      const VideoPlacement &placement,bool lanczos,Rational time,Rational alpha,const std::function<void()> &check) {
    const auto &box=placement.box;
    const SDL_Rect stage=box ? round_layout_edges(box->x,box->y,box->width,box->height) :
        SDL_Rect{0,0,layout_.width,layout_.height};
    SDL_Rect dst=stage;
    const bool rotated=c.rotation==90 || c.rotation==270;
    SDL_Rect src{0,0,rotated ? c.crop_height : c.crop_width,rotated ? c.crop_width : c.crop_height};
    // Weight the oriented raster axes by the original (or turned) pixel aspect.
    const auto unit_x=rotated ? c.aspect.den : c.aspect.num;
    const auto unit_y=rotated ? c.aspect.num : c.aspect.den;
    if (c.fit=="fit") {
      contain_layout_rect(dst,src.w*unit_x,src.h*unit_y);
    } else {
      const auto width=std::clamp(src.h*unit_y*dst.w/(dst.h*unit_x),std::int64_t(1),std::int64_t(src.w));
      const auto height=std::clamp(src.w*unit_x*dst.h/(dst.w*unit_y),std::int64_t(1),std::int64_t(src.h));
      src={(src.w-int(width))/2,(src.h-int(height))/2,int(width),int(height)};
    }
    const double scale=clip_control(c,"scale",time,1);
    const double width=dst.w*scale,height=dst.h*scale;
    const double left=dst.x+(dst.w-width)/2+clip_control(c,"x",time,0);
    const double top=dst.y+(dst.h-height)/2+clip_control(c,"y",time,0);
    const int first_x=std::max(stage.x,int(std::ceil(left-0.5)));
    const int end_x=std::min(stage.x+stage.w,int(std::ceil(left+width-0.5)));
    const int first_y=std::max(stage.y,int(std::ceil(top-0.5)));
    const int end_y=std::min(stage.y+stage.h,int(std::ceil(top+height-0.5)));
    if (first_x>=end_x || first_y>=end_y) return;
    PackedRgb scaled;
    if (lanczos) scaled=scale_lanczos(scaler_,pic,c,src,dst,check);
    const int sample_width=lanczos ? dst.w : src.w, sample_height=lanczos ? dst.h : src.h;
    for (int y=first_y;y<end_y;++y) {
      if (check && y%64==0) check();
      const int sy=std::clamp(int((y+0.5-top)*sample_height/height),0,sample_height-1);
      for (int x=first_x;x<end_x;++x) {
        const int sx=std::clamp(int((x+0.5-left)*sample_width/width),0,sample_width-1);
        const auto *rgb=lanczos ? scaled.bytes.data()+std::size_t(sy)*scaled.pitch+sx*3 :
            oriented_pixel(pic,c,src.x+sx,src.y+sy);
        blend_rgb(frame.pixels[std::size_t(y)*layout_.width+x],rgb,alpha);
      }
    }
  }

  freej_engine::FrameLease picture(const freej_engine::CompositionRequest &r,const std::function<void()> &check) {
    auto out=std::make_shared<freej_engine::Frame>();
    out->layout={unsigned(layout_.width),unsigned(layout_.height),std::size_t(layout_.width)*4,freej_engine::FrameFormat::rgba32};
    const bool has_art=layout_.scene && std::any_of(p_.clips.begin(),p_.clips.end(),
        [&](const SequenceClip &c){return c.active_at(r.begin) && layout_.placement(c).box;});
    if (has_art) out->pixels=layout_.scene->artwork;
    else out->pixels.resize(std::size_t(layout_.width)*layout_.height,0xff000000u);
    for (std::size_t n=0;n<p_.clips.size();++n) {
      const auto &c=p_.clips[n];
      if (c.kind!="video") continue;
      if (!c.active_at(r.begin)) {
        if (readers_[n]) {
          readers_[n].reset();
          pictures_[n]={};
          indices_[n]=-1;
        }
        continue;
      }
      if (check) check();
      auto index=frame_at(c,r.begin);
      if (index!=indices_[n]) {
        if (!readers_[n]) readers_[n]=std::make_unique<PictureReader>(c.source.input_path(),c.stream);
        pictures_[n]=readers_[n]->read(c.frames,index,[&]{if(check) check();return false;},delivery_color_);
        indices_[n]=index;
      }
      const auto &pic=pictures_[n];
      if (c.crop_x+c.crop_width>pic.width || c.crop_y+c.crop_height>pic.height)
        throw Error("media_error","/canvas","source geometry changed");
      const auto alpha=weight(c,r.begin)*Rational(std::llround(clip_control(c,"opacity",r.begin,1)*1000000000),1000000000);
      if (!alpha.num) continue;
      const auto &placement=layout_.placement(c);
      const bool lanczos=placement.lanczos.value_or(c.lanczos);
      if (placement.box || lanczos) {
        paint_fitted(*out,pic,c,placement,lanczos,r.begin,alpha,check);
        continue;
      }
      const auto rotated=c.rotation==90 || c.rotation==270;
      const double w=rotated ? c.crop_height : c.crop_width*real(c.aspect);
      const double h=rotated ? c.crop_width*real(c.aspect) : c.crop_height;
      const double scale=(c.fit=="fit" ? std::min(layout_.width/w,layout_.height/h) : std::max(layout_.width/w,layout_.height/h))*clip_control(c,"scale",r.begin,1);
      const double left=(layout_.width-w*scale)/2+clip_control(c,"x",r.begin,0),top=(layout_.height-h*scale)/2+clip_control(c,"y",r.begin,0);
      for (int y=0;y<layout_.height;++y) {
        if (check && y%64==0) check();
        for (int x=0;x<layout_.width;++x) {
          double u=(x+0.5-left)/(scale*w),v=(y+0.5-top)/(scale*h);
          if (u<0 || 1<=u || v<0 || 1<=v) continue;
          double sx=u,sy=v;
          // Display rotation in counterclockwise quarter turns, after crop/PAR.
          if (c.rotation==90) { sx=1-v; sy=u; }
          if (c.rotation==180) { sx=1-u; sy=1-v; }
          if (c.rotation==270) { sx=v; sy=1-u; }
          int ix=c.crop_x+std::min(c.crop_width-1,int(sx*c.crop_width));
          int iy=c.crop_y+std::min(c.crop_height-1,int(sy*c.crop_height));
          auto offset=(std::size_t(iy)*pic.width+ix)*3;
          blend_rgb(out->pixels[std::size_t(y)*layout_.width+x],pic.rgb.data()+offset,alpha);
        }
      }
    }
    paint_geometry_cues(p_,layout_,*out,r.begin,check);
    return out;
  }
  const Project &p_;
  const SequenceLayout &layout_;
  std::vector<VideoPicture> pictures_;
  std::vector<std::int64_t> indices_;
  std::vector<std::unique_ptr<PictureReader>> readers_;
  Scaler scaler_{nullptr,sws_freeContext};
  std::optional<AudioWindow> mix_;
  bool delivery_color_;
};
}

Json SubtitleAttachment::source_json() const {
  return Json::Object{{"asset",asset},{"stream",stream},{"sha256",source_digest}};
}

const VideoPlacement &SequenceLayout::placement(const SequenceClip &clip) const {
  static const VideoPlacement full_canvas;
  const auto found=placements.find(clip.id);
  return found==placements.end() ? full_canvas : found->second;
}

Project load_sequence(Json doc,const std::filesystem::path &path,ProjectLoadMode mode,bool watch_inputs) {
  fields(doc,"",{"format","version","id","revision","assets","tracks","clips","cadence","audio"},
      {"canvas","layout_scene","layouts","default_layout","design","titles","subtitle_attachments","subtitle_style","caption_glossary","effects","audio_reactions","analysis_cache","picture_fade_out","geometry_cues"});
  if (str(doc.at("format"),"/format")!="freej-edit") bad("/format","expected freej-edit");
  num(doc.at("revision"),"/revision",1);
  Project p; p.sequence=true; p.document=std::move(doc); p.project_path=std::filesystem::canonical(path);
  const auto &d=p.document;
  if (d.has("caption_glossary")) p.caption_glossary=load_caption_glossary(d.at("caption_glossary"));
  std::set<std::string> ids;
  auto id=[&](const Json &v,const std::string &field) {
    auto s=str(v,field); if (!ids.insert(s).second) bad(field,"IDs must be globally unique"); return s;
  };
  id(d.at("id"),"/id");
  const bool named=d.has("layouts");
  // Playback snapshots also need pinned inputs for unnamed layouts, so a
  // failed reload can continue reading an atomically replaced local asset.
  p.watching_inputs=watch_inputs;
  if (named) {
    if (d.has("canvas")) bad("/canvas","use the canvas inside each named layout");
    if (d.has("layout_scene")) bad("/layout_scene","use layout_scene inside a named layout");
    if (d.has("subtitle_style")) bad("/subtitle_style","use subtitle_style inside a named layout");
    if (!d.has("default_layout")) bad("/default_layout","required field is missing");
  } else {
    if (d.has("default_layout")) bad("/default_layout","requires named layouts");
    if (!d.has("canvas")) bad("/canvas","required field is missing");
    p.layouts.push_back(load_layout(p,d,""));
  }
  p.cadence=time(d.at("cadence"),"/cadence");
  if (!(Rational()<p.cadence) || Rational(240)<p.cadence) bad("/cadence","expected positive cadence <=240");
  fields(d.at("audio"),"/audio",{"sample_rate","channels"},{"master_gain"});
  p.sample_rate=num(d.at("audio").at("sample_rate"),"/audio/sample_rate",8000,192000);
  const int channels=num(d.at("audio").at("channels"),"/audio/channels",1,8);
  std::map<std::string,MediaInfo> assets;
  std::map<std::string,std::pair<std::string,std::size_t>> tracks;
  const auto &aa=array(d.at("assets"),"/assets");
  for (std::size_t n=0;n<aa.size();++n) {
    auto f="/assets/"+std::to_string(n); fields(aa[n],f,{"id","path"}); auto name=id(aa[n].at("id"),f+"/id");
    auto relative=std::filesystem::path(str(aa[n].at("path"),f+"/path"));
    if (relative.is_absolute()) bad(f+"/path","expected project-relative path");
    try { assets.emplace(name,inspect(p.project_path.parent_path()/relative,nullptr,p.watching_inputs)); }
    catch (Error &e) {e.field=f+"/path"; throw;}
  }
  load_subtitles(p,assets,ids);
  const auto &tt=array(d.at("tracks"),"/tracks");
  for (std::size_t n=0;n<tt.size();++n) {
    auto f="/tracks/"+std::to_string(n); fields(tt[n],f,{"id","kind"},{"mix"}); auto name=id(tt[n].at("id"),f+"/id");
    auto kind=str(tt[n].at("kind"),f+"/kind"); if (kind!="video" && kind!="audio") bad(f+"/kind","expected video or audio");
    tracks.emplace(name,std::make_pair(kind,n));
  }
  const auto &cc=array(d.at("clips"),"/clips");
  std::map<std::pair<std::string,int>,std::vector<FrameStamp>> picture_indexes;
  for (std::size_t n=0;n<cc.size();++n) {
    auto f="/clips/"+std::to_string(n); const auto &v=cc[n];
    fields(v,f,{"id","asset","track","stream","at","range","fade_in","fade_out","transform"});
    SequenceClip c; c.id=id(v.at("id"),f+"/id"); c.asset=str(v.at("asset"),f+"/asset"); c.track=str(v.at("track"),f+"/track");
    if (!assets.count(c.asset)) bad(f+"/asset","unknown asset ID");
    if (!tracks.count(c.track)) bad(f+"/track","unknown track ID");
    c.source=assets.at(c.asset); c.kind=tracks.at(c.track).first;
    c.stream=num(v.at("stream"),f+"/stream",0,INT_MAX);
    if (std::size_t(c.stream)>=c.source.streams.size() || str(c.source.streams[c.stream].at("type"),f)!=c.kind)
      bad(f+"/stream","stream does not match track kind");
    const auto &stream=c.source.streams[c.stream];
    if (!std::get<bool>(stream.at("decodable").value)) throw Error("unavailable_capability",f+"/stream","decoder unavailable");
    c.at=time(v.at("at"),f+"/at"); c.fade_in=time(v.at("fade_in"),f+"/fade_in"); c.fade_out=time(v.at("fade_out"),f+"/fade_out");
    if (c.at<Rational() || c.fade_in<Rational() || c.fade_out<Rational()) bad(f,"negative placement or fade");
    const auto &range=v.at("range"); fields(range,f+"/range",{"unit","start","end"}); auto unit=str(range.at("unit"),f+"/range/unit");
    if (c.kind=="video") {
      const auto [index,inserted]=picture_indexes.try_emplace({c.asset,c.stream});
      if (inserted) index->second=scan_video(c.source.input_path(),c.stream);
      c.frames=index->second;
    }
    if (unit=="frames" && c.kind=="video") {
      auto begin=num(range.at("start"),f+"/range/start"),end=num(range.at("end"),f+"/range/end");
      if (end<=begin || std::uint64_t(end)>c.frames.size()) bad(f+"/range","invalid displayed frame handles");
      c.begin=c.frames[begin].begin; c.end=c.frames[end-1].end;
    } else if (unit=="time") {
      c.begin=time(range.at("start"),f+"/range/start"); c.end=time(range.at("end"),f+"/range/end");
    } else bad(f+"/range/unit","audio requires time; video accepts frames or time");
    if (!(c.begin<c.end)) bad(f+"/range","expected nonempty half-open range");
    if (duration(c)<c.fade_in+c.fade_out) bad(f+"/fade_in","transitions exceed available trimmed handles");
    if (c.kind=="audio") {
      if (v.at("transform").has("box")) bad(f+"/transform/box","named box requires a video clip");
      if (!v.at("transform").null()) bad(f+"/transform","audio transform must be null");
      auto data=validate_audio(c.source.input_path(),c.stream,c.begin,c.end,c.audio_index);
      if (!data.has_samples || c.begin<data.origin || data.end<c.end) bad(f+"/range","audio trim exceeds decoded source handles");
      c.available_begin=data.origin; c.available_end=data.end;
      p.audio_channels=channels;
    } else {
      if (c.frames.empty() || c.begin<c.frames.front().begin || c.frames.back().end<c.end) bad(f+"/range","video trim exceeds displayed source handles");
      auto transfer=str(stream.at("color").at("transfer"),f);
      auto pixel=str(stream.at("pixel_format"),f);
      const auto *description=av_pix_fmt_desc_get(av_get_pix_fmt(pixel.c_str()));
      // read_picture is an 8-bit SDR RGB adapter; reject known HDR explicitly.
      if (!description || description->comp[0].depth>8 || transfer=="smpte2084" || transfer=="arib-std-b67")
        throw Error("unavailable_capability",f,"sequence requires 8-bit SDR sources");
      const auto &t=v.at("transform"); fields(t,f+"/transform",{"fit","rotation","crop"},{"controls","box","sampling"});
      if (t.has("box")) {
        if (named) bad(f+"/transform/box","use clip_placements inside a named layout");
        auto &layout=p.layouts.front();
        layout.placements[c.id].box=resolve_box(layout,t.at("box"),f+"/transform/box");
      }
      if (t.has("sampling")) c.lanczos=lanczos_sampling(t.at("sampling"),f+"/transform/sampling");
      if(t.has("controls")) c.controls=load_clip_controls(t.at("controls"),f+"/transform/controls");
      c.fit=str(t.at("fit"),f+"/transform/fit"); if(c.fit!="fit" && c.fit!="fill") bad(f+"/transform/fit","expected fit or fill");
      c.rotation=num(t.at("rotation"),f+"/transform/rotation",0,270);
      if (c.rotation%90) bad(f+"/transform/rotation","expected counterclockwise quarter turns");
      if (!stream.at("rotation_degrees").null()) {
        double rotation=std::get<double>(stream.at("rotation_degrees").value);
        if (!std::isfinite(rotation) || std::abs(rotation/90-std::round(rotation/90))>1e-6)
          throw Error("unavailable_capability",f,"only quarter-turn source display matrices are supported");
        c.rotation=((c.rotation+int(std::round(rotation)))%360+360)%360;
      }
      c.crop_width=num(stream.at("width"),f,1,16384); c.crop_height=num(stream.at("height"),f,1,16384);
      if (!t.at("crop").null()) {
        const auto &crop=t.at("crop"); fields(crop,f+"/transform/crop",{"x","y","width","height"});
        c.crop_x=num(crop.at("x"),f,0,c.crop_width-1); c.crop_y=num(crop.at("y"),f,0,c.crop_height-1);
        c.crop_width=num(crop.at("width"),f,1,c.crop_width-c.crop_x);
        c.crop_height=num(crop.at("height"),f,1,c.crop_height-c.crop_y);
      }
      c.aspect=time(stream.at("sample_aspect"),f); if (!(Rational()<c.aspect)) c.aspect=Rational(1);
    }
    p.finish=std::max(p.finish,c.at+duration(c)); p.clips.push_back(std::move(c));
  }
  std::stable_sort(p.clips.begin(),p.clips.end(),[&](const auto &a,const auto &b){return tracks.at(a.track).second<tracks.at(b.track).second;});
  // Keep the legacy metadata anchor for encoder color tags; no implicit audio link.
  auto video=std::find_if(p.clips.begin(),p.clips.end(),[](const auto &c){return c.kind=="video";});
  if (p.clips.empty()) bad("/clips","a sequence requires at least one clip");
  if (video != p.clips.end()) {
    p.source = video->source;
    p.video_stream = video->stream;
  } else {
    p.source = p.clips.front().source;
  }
  load_mix(p);
  if (named) load_named_layouts(p);
  else {
    std::size_t title_pixels=0;
    load_titles(p,p.layouts.front(),nullptr,"",title_pixels);
    load_layout_subtitles(p,p.layouts.front(),d,"");
  }
  if (d.has("picture_fade_out")) {
    p.picture_fade_out=time(d.at("picture_fade_out"),"/picture_fade_out");
    if (p.picture_fade_out<Rational() || p.finish<p.picture_fade_out)
      bad("/picture_fade_out","picture fade must fit inside the sequence duration");
  }
  p.width=p.layout().width;
  p.height=p.layout().height;
  load_geometry_cues(p,ids);
  load_effects(p);
  load_reactions(p,mode);
  return p;
}

Rational Project::picture_gain(Rational at) const {
  if (!picture_fade_out.num || !(finish-picture_fade_out<at)) return Rational(1);
  if (!(at<finish)) return Rational();
  return (finish-at)*Rational(picture_fade_out.den,picture_fade_out.num);
}

Json sequence_report(const Project &p) {
  Json::Array sources;
  std::set<std::pair<std::string,int>> picture_indexes;
  std::int64_t picture_clip_count=0;
  for (const auto &clip:p.clips) if (clip.kind=="video") {
    ++picture_clip_count;
    picture_indexes.emplace(clip.asset,clip.stream);
  }
  for(const auto &c:p.clips) sources.emplace_back(Json::Object{{"source",identity(c)},{"at",c.at.json()},
      {"end",(c.at+duration(c)).json()},{"handles",handles(c)}});
  Json::Object resolved{
      {"sources",std::move(sources)},{"titles",title_report(p.layout())},{"effects",effect_explain(p,{})},{"output_frame_count",p.output_count()},
      {"output_sample_count",p.sample_at(p.finish)},{"duration",p.finish.json()},
      {"picture_indexes",Json::Object{{"built",std::int64_t(picture_indexes.size())},
          {"reused",picture_clip_count-std::int64_t(picture_indexes.size())}}},
      {"sampling","picture interval hold; nearest pixel center by default, optional Lanczos; differing-rate PCM linear resampling, equal-rate interval hold"},{"mix",mix_report(p)},
      {"audio_reactions",p.reactions},
      {"composition","tracks bottom-to-top, clips in document order; straight alpha over opaque black; SDR RGB code-value interpolation"}};
  if (p.picture_fade_out.num)
    resolved["picture_fade_out"]=Json::Object{{"start",(p.finish-p.picture_fade_out).json()},
        {"end",p.finish.json()},{"end_gain",p.picture_gain(p.finish).json()}};
  if (!p.subtitles.empty()) {
    resolved["subtitle_attachments"]=subtitle_report(p);
    resolved["subtitle_style"]=subtitle_style_report(p.layout());
  }
  if (!p.geometry_cues.empty()) resolved["geometry_cues"]=geometry_cue_report(p);
  if (!p.layout().id.empty()) {
    Json::Array layouts;
    for (const auto &layout:p.layouts) {
      Json::Array video;
      for (const auto &clip:p.clips) if (clip.kind=="video") {
        const auto &placement=layout.placement(clip);
        video.emplace_back(Json::Object{{"clip",clip.id},{"destination",destination_report(layout,placement)},
            {"sampling",placement.lanczos.value_or(clip.lanczos) ? "lanczos" : "nearest"}});
      }
      Json::Object view{{"id",layout.id},{"canvas",Json::Object{{"width",layout.width},{"height",layout.height}}},
          {"video",std::move(video)},{"titles",title_report(layout)}};
      if (!p.subtitles.empty()) view["subtitle_style"]=subtitle_style_report(layout);
      layouts.emplace_back(std::move(view));
    }
    resolved["layouts"]=std::move(layouts);
    resolved["default_layout"]=p.layout().id;
  }
  return Json::Object{{"ok",true},{"version",2},{"project",p.document},{"resolved",std::move(resolved)}};
}
Json sequence_explain(const Project &p,std::int64_t index) {
  const auto &layout=p.layout();
  const auto r=p.request(index); Json::Array video,audio;
  for (const auto &c:p.clips) {
    if (c.kind=="video" && c.active_at(r.begin)) {
      const auto &placement=layout.placement(c);
      video.emplace_back(Json::Object{{"source",identity(c)},
        {"frame",c.frames[frame_at(c,r.begin)].json()},{"source_time",c.source_time(r.begin).json()},
        {"destination",destination_report(layout,placement)},
        {"sampling",placement.lanczos.value_or(c.lanczos) ? "lanczos" : "nearest"},
        {"alpha",(weight(c,r.begin)*Rational(std::llround(clip_control(c,"opacity",r.begin,1)*1000000000),1000000000)).json()},
        {"controls",Json::Object{{"opacity",clip_control(c,"opacity",r.begin,1)},{"x",clip_control(c,"x",r.begin,0)},
          {"y",clip_control(c,"y",r.begin,0)},{"scale",clip_control(c,"scale",r.begin,1)}}},{"handles",handles(c)}});
    }
    if (c.kind=="audio") {
      const auto &track=*std::find_if(p.audio_tracks.begin(),p.audio_tracks.end(),[&](auto &t){return t.id==c.track;});
      auto at=c.at+track.delay;
      auto first=std::max(r.first_sample,ceiling(at*Rational(p.sample_rate)));
      auto end=std::min(r.end_sample,ceiling((at+duration(c))*Rational(p.sample_rate)));
      if (first<end) audio.emplace_back(Json::Object{{"source",identity(c)},{"output_first_sample",first},{"output_end_sample",end},
          {"source_begin",(c.begin+Rational(first,p.sample_rate)-at).json()},
          {"gain_first",weight(c,Rational(first,p.sample_rate)-track.delay).json()},
          {"gain_last",weight(c,Rational(end-1,p.sample_rate)-track.delay).json()},{"handles",handles(c)},
          {"track_gain",track.gain},{"mute",track.mute},{"delay",track.delay.json()},
          {"sidechain",track.sidechain.empty() ? Json():Json(track.sidechain)}});
    }
  }
  Json::Object result{{"ok",true},{"version",2},{"frame",index},{"output",Json::Object{{"begin",r.begin.json()},
      {"end",r.end.json()},{"first_sample",r.first_sample},{"end_sample",r.end_sample},{"frame_count",p.output_count()}}},
      {"video",std::move(video)},{"audio",std::move(audio)},{"mix",mix_report(p)},{"titles",title_explain(layout,r.begin)},{"effects",effect_explain(p,r.begin)},
      {"audio_reactions",reaction_explain(p,r.begin)}};
  if (!p.subtitles.empty()) result["subtitles"]=subtitle_explain(p,layout,r.begin);
  if (!p.geometry_cues.empty()) result["geometry_cues"]=geometry_cue_report(p,r.begin);
  if (p.picture_fade_out.num) result["picture_gain"]=p.picture_gain(r.begin).json();
  if (!layout.id.empty()) result["layout"]=layout.id;
  return result;
}
std::shared_ptr<freej_engine::CompositionSource> sequence_source(const Project &p,const SequenceLayout &layout,
    bool delivery_color,bool include_audio) {
  return std::make_shared<SequenceSource>(p,layout,delivery_color,include_audio);
}
}
