#include "render.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
extern "C" {
#include <libavutil/pixdesc.h>
}

namespace freej_edit {
namespace {
[[noreturn]] void bad(const std::string &field,const std::string &message) {
  throw Error("invalid_request",field,message);
}
void fields(const Json &v,const std::string &path,std::initializer_list<const char *> keys) {
  const auto *obj=std::get_if<Json::Object>(&v.value);
  if (!obj) bad(path,"expected an object");
  for (const auto &[k,value]:*obj) {
    (void)value;
    bool optional=(path.empty() && (k=="titles" || k=="effects")) || (path.ends_with("/transform") && k=="controls");
    if (!optional && std::none_of(keys.begin(),keys.end(),[&](const char *key){return k==key;})) bad(path+"/"+k,"unknown field");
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
bool active(const SequenceClip &c,Rational t) { return !(t<c.at) && t<c.at+duration(c); }
Rational weight(const SequenceClip &c,Rational t) {
  if (!active(c,t)) return {};
  auto elapsed=t-c.at,remaining=c.at+duration(c)-t;
  Rational value(1);
  if (Rational()<c.fade_in && elapsed<c.fade_in)
    value=elapsed*Rational(c.fade_in.den,c.fade_in.num);
  if (Rational()<c.fade_out && remaining<c.fade_out)
    value=std::min(value,remaining*Rational(c.fade_out.den,c.fade_out.num));
  return value;
}
std::int64_t frame_at(const SequenceClip &c,Rational output) {
  auto source=c.begin+output-c.at;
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

class SequenceSource final : public freej_engine::CompositionSource {
public:
  explicit SequenceSource(const Project &p):p_(p),pictures_(p.clips.size()),indices_(p.clips.size(),-1),audio_(p.clips.size()) {
    for (std::size_t n=0;n<p.clips.size();++n) {
      const auto &c=p.clips[n];
      if (c.kind=="audio") {
        audio_[n]=read_audio(c.source.path,c.stream,c.begin-Rational(1,p.sample_rate),c.end);
        const auto &data=audio_[n];
        // A declared trim is a handle, never an implicit pad beyond the source.
        if (!data.has_samples || c.begin<data.origin || data.end<c.end)
          bad("/clips/"+std::to_string(n)+"/range","audio trim exceeds decoded source handles");
      }
    }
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
    if (!p_.audio_channels) return result;
    result.channels=p_.audio_channels;
    auto count=r.end_sample-r.first_sample;
    if (std::uint64_t(count)>std::numeric_limits<std::size_t>::max()/result.channels)
      throw Error("unavailable_capability","/audio","PCM span exceeds addressable storage");
    result.samples.resize(std::size_t(count)*result.channels,0.0f);
    for (std::size_t n=0;n<p_.clips.size();++n) {
      const auto &c=p_.clips[n]; if (c.kind!="audio") continue;
      const auto first=std::max(r.first_sample,ceiling(c.at*Rational(p_.sample_rate)));
      const auto end=std::min(r.end_sample,ceiling((c.at+duration(c))*Rational(p_.sample_rate)));
      std::size_t b=0;
      for (auto i=first;i<end;++i) {
        if ((i-first)%4096==0) control.checkpoint();
        const auto output=Rational(i,p_.sample_rate),source=c.begin+output-c.at;
        while (b<audio_[n].blocks.size() && !(source<audio_[n].blocks[b].begin+
            Rational(audio_[n].blocks[b].count(),p_.sample_rate))) ++b;
        if (b==audio_[n].blocks.size() || source<audio_[n].blocks[b].begin) continue; // timestamped source silence
        const auto &block=audio_[n].blocks[b];
        if (block.channels!=result.channels || block.sample_rate!=p_.sample_rate)
          throw Error("unavailable_capability","/audio","PCM geometry changed");
        // Zero-order sample hold: choose the sample interval containing source time.
        auto position=(source-block.begin)*Rational(p_.sample_rate);
        auto sample=position.num/position.den;
        auto gain=float(real(weight(c,output)));
        for (int channel=0;channel<result.channels;++channel)
          result.samples[std::size_t(i-r.first_sample)*result.channels+channel]+=
              block.samples[std::size_t(sample)*result.channels+channel]*gain;
      }
    }
    return result;
  }
private:
  freej_engine::FrameLease picture(const freej_engine::CompositionRequest &r,const std::function<void()> &check) {
    auto out=std::make_shared<freej_engine::Frame>();
    out->layout={unsigned(p_.width),unsigned(p_.height),std::size_t(p_.width)*4,freej_engine::FrameFormat::rgba32};
    out->pixels.resize(std::size_t(p_.width)*p_.height,0xff000000u);
    for (std::size_t n=0;n<p_.clips.size();++n) {
      const auto &c=p_.clips[n]; if (c.kind!="video" || !active(c,r.begin)) continue;
      if (check) check();
      auto index=frame_at(c,r.begin);
      if (index!=indices_[n]) {
        pictures_[n]=read_picture(c.source.path,c.stream,c.frames,index,false,[&]{if(check) check();return false;});
        indices_[n]=index;
      }
      const auto &pic=pictures_[n];
      if (c.crop_x+c.crop_width>pic.width || c.crop_y+c.crop_height>pic.height)
        throw Error("media_error","/canvas","source geometry changed");
      const auto rotated=c.rotation==90 || c.rotation==270;
      const double w=rotated ? c.crop_height : c.crop_width*real(c.aspect);
      const double h=rotated ? c.crop_width*real(c.aspect) : c.crop_height;
      const double scale=(c.fit=="fit" ? std::min(p_.width/w,p_.height/h) : std::max(p_.width/w,p_.height/h))*clip_control(c,"scale",r.begin,1);
      const double left=(p_.width-w*scale)/2+clip_control(c,"x",r.begin,0),top=(p_.height-h*scale)/2+clip_control(c,"y",r.begin,0);
      const auto alpha=weight(c,r.begin)*Rational(std::llround(clip_control(c,"opacity",r.begin,1)*1000000000),1000000000);
      for (int y=0;y<p_.height;++y) {
        if (check && y%64==0) check();
        for (int x=0;x<p_.width;++x) {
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
          auto &pixel=out->pixels[std::size_t(y)*p_.width+x];
          std::uint32_t value=0xff000000u;
          for (int component=0;component<3;++component) {
            int shift=16-component*8;
            // Exact rational alpha, nearest integer with half rounded upward.
            __int128 mixed=__int128(pic.rgb[offset+component])*alpha.num+
                __int128((pixel>>shift)&255)*(alpha.den-alpha.num);
            value|=std::uint32_t((mixed+alpha.den/2)/alpha.den)<<shift;
          }
          pixel=value;
        }
      }
    }
    return out;
  }
  const Project &p_;
  std::vector<VideoPicture> pictures_;
  std::vector<std::int64_t> indices_;
  std::vector<AudioData> audio_;
};
}

Project load_sequence(Json doc,const std::filesystem::path &path) {
  fields(doc,"",{"format","version","id","revision","assets","tracks","clips","canvas","cadence","audio"});
  if (str(doc.at("format"),"/format")!="freej-edit") bad("/format","expected freej-edit");
  num(doc.at("revision"),"/revision",1);
  Project p; p.sequence=true; p.document=std::move(doc); p.project_path=std::filesystem::canonical(path);
  const auto &d=p.document;
  std::set<std::string> ids;
  auto id=[&](const Json &v,const std::string &field) {
    auto s=str(v,field); if (!ids.insert(s).second) bad(field,"IDs must be globally unique"); return s;
  };
  id(d.at("id"),"/id");
  fields(d.at("canvas"),"/canvas",{"width","height"});
  p.width=num(d.at("canvas").at("width"),"/canvas/width",1,16384);
  p.height=num(d.at("canvas").at("height"),"/canvas/height",1,16384);
  p.cadence=time(d.at("cadence"),"/cadence");
  if (!(Rational()<p.cadence) || Rational(240)<p.cadence) bad("/cadence","expected positive cadence <=240");
  fields(d.at("audio"),"/audio",{"sample_rate","channels"});
  p.sample_rate=num(d.at("audio").at("sample_rate"),"/audio/sample_rate",8000,192000);
  const int channels=num(d.at("audio").at("channels"),"/audio/channels",1,8);
  std::map<std::string,MediaInfo> assets;
  std::map<std::string,std::pair<std::string,std::size_t>> tracks;
  const auto &aa=array(d.at("assets"),"/assets");
  for (std::size_t n=0;n<aa.size();++n) {
    auto f="/assets/"+std::to_string(n); fields(aa[n],f,{"id","path"}); auto name=id(aa[n].at("id"),f+"/id");
    auto relative=std::filesystem::path(str(aa[n].at("path"),f+"/path"));
    if (relative.is_absolute()) bad(f+"/path","expected project-relative path");
    try { assets.emplace(name,inspect(p.project_path.parent_path()/relative)); }
    catch (Error &e) {e.field=f+"/path"; throw;}
  }
  const auto &tt=array(d.at("tracks"),"/tracks");
  for (std::size_t n=0;n<tt.size();++n) {
    auto f="/tracks/"+std::to_string(n); fields(tt[n],f,{"id","kind"}); auto name=id(tt[n].at("id"),f+"/id");
    auto kind=str(tt[n].at("kind"),f+"/kind"); if (kind!="video" && kind!="audio") bad(f+"/kind","expected video or audio");
    tracks.emplace(name,std::make_pair(kind,n));
  }
  const auto &cc=array(d.at("clips"),"/clips");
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
    if (c.kind=="video") c.frames=scan_video(c.source.path,c.stream);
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
      if (!v.at("transform").null()) bad(f+"/transform","audio transform must be null");
      if (num(stream.at("sample_rate"),f)!=p.sample_rate || num(stream.at("channels"),f)!=channels)
        throw Error("unavailable_capability",f+"/stream","sequence audio requires common source sample rate and channel count");
      auto data=read_audio(c.source.path,c.stream,c.begin,c.end);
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
      const auto &t=v.at("transform"); fields(t,f+"/transform",{"fit","rotation","crop"});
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
  if(video==p.clips.end()) bad("/clips","a sequence requires a video clip");
  p.source=video->source; p.video_stream=video->stream;
  load_titles(p);
  load_effects(p);
  return p;
}

Json sequence_report(const Project &p) {
  Json::Array sources;
  for(const auto &c:p.clips) sources.emplace_back(Json::Object{{"source",identity(c)},{"at",c.at.json()},
      {"end",(c.at+duration(c)).json()},{"handles",handles(c)}});
  return Json::Object{{"ok",true},{"version",2},{"project",p.document},{"resolved",Json::Object{
      {"sources",std::move(sources)},{"titles",title_report(p)},{"effects",effect_explain(p,{})},{"output_frame_count",p.output_count()},
      {"output_sample_count",p.sample_at(p.finish)},{"duration",p.finish.json()},
      {"sampling","picture interval hold; nearest pixel center; PCM zero-order hold"},
      {"composition","tracks bottom-to-top, clips in document order; straight alpha over opaque black; SDR RGB code-value interpolation"}}}};
}
Json sequence_explain(const Project &p,std::int64_t index) {
  const auto r=p.request(index); Json::Array video,audio;
  for (const auto &c:p.clips) {
    if (c.kind=="video" && active(c,r.begin)) video.emplace_back(Json::Object{{"source",identity(c)},
        {"frame",c.frames[frame_at(c,r.begin)].json()},{"source_time",(c.begin+r.begin-c.at).json()},
        {"alpha",(weight(c,r.begin)*Rational(std::llround(clip_control(c,"opacity",r.begin,1)*1000000000),1000000000)).json()},
        {"controls",Json::Object{{"opacity",clip_control(c,"opacity",r.begin,1)},{"x",clip_control(c,"x",r.begin,0)},
          {"y",clip_control(c,"y",r.begin,0)},{"scale",clip_control(c,"scale",r.begin,1)}}},{"handles",handles(c)}});
    if (c.kind=="audio") {
      auto first=std::max(r.first_sample,ceiling(c.at*Rational(p.sample_rate)));
      auto end=std::min(r.end_sample,ceiling((c.at+duration(c))*Rational(p.sample_rate)));
      if (first<end) audio.emplace_back(Json::Object{{"source",identity(c)},{"output_first_sample",first},{"output_end_sample",end},
          {"source_begin",(c.begin+Rational(first,p.sample_rate)-c.at).json()},
          {"gain_first",weight(c,Rational(first,p.sample_rate)).json()},
          {"gain_last",weight(c,Rational(end-1,p.sample_rate)).json()},{"handles",handles(c)}});
    }
  }
  return Json::Object{{"ok",true},{"version",2},{"frame",index},{"output",Json::Object{{"begin",r.begin.json()},
      {"end",r.end.json()},{"first_sample",r.first_sample},{"end_sample",r.end_sample},{"frame_count",p.output_count()}}},
      {"video",std::move(video)},{"audio",std::move(audio)},{"titles",title_explain(p,r.begin)},{"effects",effect_explain(p,r.begin)}};
}
std::shared_ptr<freej_engine::CompositionSource> sequence_source(const Project &p) {return std::make_shared<SequenceSource>(p);}
}
