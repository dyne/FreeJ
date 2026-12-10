#include "render.h"
#include "../rgba_pixels.h"
#include "analysis.h"
#include "play_profile.h"
#include "play_progress.h"
#include "title_design.h"
#include "../include/text_layout.h"
#include <config.h>
#include <layout_fit.h>
#include <algorithm>
#include <climits>
#include <cmath>
#include <fstream>
#include <iterator>
#include <regex>
#include <set>
#include <sstream>

namespace freej_edit {
namespace {
[[noreturn]] void bad(const std::string &f,const std::string &m) { throw Error("invalid_request",f,m); }
void fields(const Json &v,const std::string &f,std::initializer_list<const char *> keys) {
  auto o=std::get_if<Json::Object>(&v.value); if(!o) bad(f,"expected object");
  for(auto &[key,value]:*o) if(std::none_of(keys.begin(),keys.end(),[&](auto k){return key==k;})) bad(f+"/"+key,"unknown field");
  for(auto k:keys) if(!v.has(k)) bad(f+"/"+k,"required field is missing");
}
std::string str(const Json &v,const std::string &f) {
  auto s=std::get_if<std::string>(&v.value);
  if(!s || s->empty() || s->find('\0')!=std::string::npos) bad(f,"expected nonempty string without NUL"); return *s;
}
int number(const Json &v,const std::string &f,int low,int high) {
  auto n=std::get_if<std::int64_t>(&v.value); if(!n || *n<low || high<*n) bad(f,"integer outside permitted range");return int(*n);
}
Rational time(const Json &v,const std::string &f) {
  fields(v,f,{"num","den"});return {number(v.at("num"),f,0,INT_MAX),number(v.at("den"),f,1,INT_MAX)};
}
std::vector<std::uint8_t> bytes(const std::filesystem::path &p,const std::string &f,std::size_t limit,
    const char *missing="missing_font") {
  std::ifstream in(p,std::ios::binary);if(!in) throw Error(missing,f,"could not open local file: "+p.string());
  std::vector<std::uint8_t> data;char c;
  while(in.get(c)) {if(data.size()==limit) bad(f,"file exceeds size limit");data.push_back(static_cast<unsigned char>(c));}
  if(!in.eof()) bad(f,"could not read complete file");return data;
}
std::uint32_t color(const Json &v,const std::string &f) {
  auto s=str(v,f); if(s.size()!=9 || s[0]!='#' || s.find_first_not_of("0123456789abcdefABCDEF",1)!=std::string::npos) bad(f,"expected #RRGGBBAA");
  return std::stoul(s.substr(1),nullptr,16);
}
// Packed internal ARGB; source-over at each layer, with deterministic integer rounding.
void over(std::uint32_t &dst,std::uint32_t rgba,int coverage=255) {
  unsigned a=((rgba&255)*coverage+127)/255, da=dst>>24;
  unsigned out=a+(da*(255-a)+127)/255;if(!out) {dst=0;return;}
  std::uint32_t value=out<<24;
  for(int shift=0;shift<24;shift+=8) {
    auto c=(rgba>>(shift+8))&255, d=(dst>>shift)&255;
    auto premul=c*a+(d*da*(255-a)+127)/255;
    value|=((premul+out/2)/out)<<shift;
  }
  dst=value;
}
Json bounds(int l,int t,int r,int b) {
  if(r<=l || b<=t) return nullptr;
  return Json::Object{{"x",l},{"y",t},{"width",r-l},{"height",b-t}};
}
Json bounds(TextBounds box) {
  return bounds(box.left,box.top,box.right,box.bottom);
}
const char *canvas_format(const SequenceLayout &layout) {
  return layout.width==layout.height ? "square" : (layout.width>layout.height ? "landscape" : "portrait");
}
Title rasterize_title(const Project &p,Json v,const std::string &f,int width,int height,
    std::size_t &total_pixels,const std::map<std::string,std::pair<int,int>> &positions,
    bool infer_duration=false,const SubtitleCue *subtitle=nullptr,const SubtitleStyle *subtitle_style=nullptr) {
    std::string anchor;
    if (v.has("anchor")) {
      anchor = str(v.at("anchor"), f+"/anchor");
      std::get<Json::Object>(v.value).erase("anchor");
    }
    fields(v,f,{"id","text","begin","end","font","size","wrap_width","align","padding","foreground","background","outline","safe","transform"});
    Title c;c.id=str(v.at("id"),f+"/id");
    c.text=str(v.at("text"),f+"/text");if(c.text.size()>16384) throw Error("text_overflow",f+"/text","text exceeds 16384 UTF-8 bytes");
    if (subtitle) {
      c.begin=subtitle->begin;
      c.end=subtitle->end;
    } else {
      c.begin=time(v.at("begin"),f+"/begin");c.end=time(v.at("end"),f+"/end");
      if(!(c.begin<c.end) || (!infer_duration && p.finish-p.begin<c.end))
        bad(f+"/end","expected nonempty cue inside project duration");
    }
    std::vector<std::uint8_t> title_font;
    if (subtitle_style) {
      c.font=subtitle_style->font;
      c.digest=subtitle_style->font_digest;
    } else {
      fields(v.at("font"),f+"/font",{"path","sha256"});
      auto path=std::filesystem::path(str(v.at("font").at("path"),f+"/font/path"));
      if(path.is_absolute()) bad(f+"/font/path","expected project-relative font asset");
      c.font=(p.project_path.parent_path()/path).lexically_normal().string();
      c.digest=str(v.at("font").at("sha256"),f+"/font/sha256");
      title_font=bytes(c.font,f+"/font/path",32*1024*1024);
      if(c.digest!=digest_bytes(title_font.data(),title_font.size()))
        throw Error("font_digest_mismatch",f+"/font/sha256","font bytes do not match pinned digest");
    }
    int size=number(v.at("size"),f+"/size",1,512),wrap=number(v.at("wrap_width"),f+"/wrap_width",1,8192);
    auto align=str(v.at("align"),f+"/align");if(align!="left" && align!="center" && align!="right") bad(f+"/align","expected left, center or right");
    int pad=number(v.at("padding"),f+"/padding",0,128);
    auto fg=color(v.at("foreground"),f+"/foreground"),bg=color(v.at("background"),f+"/background");
    fields(v.at("outline"),f+"/outline",{"width","color"});
    int stroke=number(v.at("outline").at("width"),f+"/outline/width",0,8);
    auto ink=color(v.at("outline").at("color"),f+"/outline/color");
    fields(v.at("safe"),f+"/safe",{"left","top","right","bottom"});
    int sl=number(v.at("safe").at("left"),f+"/safe/left",0,width),sr=number(v.at("safe").at("right"),f+"/safe/right",0,width);
    int st=number(v.at("safe").at("top"),f+"/safe/top",0,height),sb=number(v.at("safe").at("bottom"),f+"/safe/bottom",0,height);
    if(sl+sr>=width || st+sb>=height) bad(f+"/safe","safe area must be nonempty");
    c.safe={sl,st,width-sr,height-sb};
    fields(v.at("transform"),f+"/transform",{"x","y","scale","rotation"});
    c.x=number(v.at("transform").at("x"),f+"/transform/x",-32768,32768);c.y=number(v.at("transform").at("y"),f+"/transform/y",-32768,32768);
    if (const auto position=positions.find(c.id);position!=positions.end()) {
      c.x=position->second.first;
      c.y=position->second.second;
    }
    auto scale=time(v.at("transform").at("scale"),f+"/transform/scale");
    if(scale<Rational(1,16) || Rational(16)<scale) bad(f+"/transform/scale","expected 1/16..16");
    int rotation=number(v.at("transform").at("rotation"),f+"/transform/rotation",0,270);
    if(rotation%90) bad(f+"/transform/rotation","expected counterclockwise quarter turns");
#ifdef WITH_TEXTLAYER
    freej_text::Raster raster;
    try {raster=freej_text::raster(subtitle_style ? *subtitle_style->font_bytes : title_font,size,c.text,wrap,align);}
    catch(const std::runtime_error &e) {
      std::string m=e.what(),code=m.substr(0,m.find(':'));
      if(code!="missing_glyph" && code!="text_overflow" && code!="invalid_utf8") code="font_error";
      throw Error(code,f+"/text",m);
    }
    int w=raster.width+2*(pad+stroke),h=raster.height+2*(pad+stroke);
    if(w>8192 || h>8192 || std::uint64_t(w)*h>16*1024*1024) throw Error("text_overflow",f,"padded raster exceeds limit");
    std::vector<std::uint32_t> pixels(std::size_t(w)*h,0);
    for(auto &pixel:pixels) over(pixel,bg);
    auto alpha=[&](int x,int y)->int {
      x-=pad+stroke;y-=pad+stroke;
      return x<0 || y<0 || x>=raster.width || y>=raster.height ? 0 : raster.alpha[std::size_t(y)*raster.width+x];
    };
    for(int y=0;y<h;++y) for(int x=0;x<w;++x) {
      auto &pixel=pixels[std::size_t(y)*w+x];
      if(stroke) {int a=0;for(int dy=-stroke;dy<=stroke;++dy) for(int dx=-stroke;dx<=stroke;++dx) a=std::max(a,alpha(x+dx,y+dy));over(pixel,ink,a);}
      over(pixel,fg,alpha(x,y));
    }
    int rw=rotation%180 ? h:w,rh=rotation%180 ? w:h;
    c.width=int(ceiling(Rational(rw)*scale));c.height=int(ceiling(Rational(rh)*scale));
    if(c.width>8192 || c.height>8192 || std::uint64_t(c.width)*c.height>16*1024*1024) throw Error("text_overflow",f,"transformed raster exceeds limit");
    if (!anchor.empty()) {
      const int free_x = width - sl - sr - c.width;
      const int free_y = height - st - sb - c.height;
      c.anchor_x = anchor.ends_with("left") ? 0 : anchor.ends_with("right") ? 2 : 1;
      c.x += sl + free_x*c.anchor_x/2;
      c.anchor_y = anchor.starts_with("top") ? 0 : anchor.starts_with("bottom") ? 2 : 1;
      c.y += st + free_y*c.anchor_y/2;
    }
    total_pixels+=std::size_t(c.width)*c.height;
    if(total_pixels>32*1024*1024)
      throw Error("text_overflow",f,subtitle_style ? "active caption rasters exceed 32 megapixels"
                                                : "project title rasters exceed 32 megapixels");
    c.pixels.resize(std::size_t(c.width)*c.height);
    int l=c.width,t=c.height,r=0,b=0;
    int vl=width,vt=height,vr=0,vb=0;
    for(int y=0;y<c.height;++y) for(int x=0;x<c.width;++x) {
      int u=std::min(rw-1,int((2LL*x+1)*scale.den/(2*scale.num))),vv=std::min(rh-1,int((2LL*y+1)*scale.den/(2*scale.num)));
      int sx=u,sy=vv;
      if(rotation==90) {sx=w-1-vv;sy=u;}
      if(rotation==180) {sx=w-1-u;sy=h-1-vv;}
      if(rotation==270) {sx=vv;sy=h-1-u;}
      auto pixel=pixels[std::size_t(sy)*w+sx];c.pixels[std::size_t(y)*c.width+x]=pixel;
      if(pixel>>24) {
        l=std::min(l,x);t=std::min(t,y);r=std::max(r,x+1);b=std::max(b,y+1);
        const int dx=c.x+x,dy=c.y+y;
        if(dx>=0 && dx<width && dy>=0 && dy<height) {
          vl=std::min(vl,dx);vt=std::min(vt,dy);vr=std::max(vr,dx+1);vb=std::max(vb,dy+1);
        }
      }
    }
    Json::Array edges,clipped;
    if(l<r) {
      if(c.x+l<sl) edges.emplace_back("left");if(c.y+t<st) edges.emplace_back("top");
      if(c.x+r>width-sr) edges.emplace_back("right");if(c.y+b>height-sb) edges.emplace_back("bottom");
      if(c.x+l<0) clipped.emplace_back("left");if(c.y+t<0) clipped.emplace_back("top");
      if(c.x+r>width) clipped.emplace_back("right");if(c.y+b>height) clipped.emplace_back("bottom");
    }
    c.metadata=Json::Object{{"id",c.id},{"begin",c.begin.json()},{"end",c.end.json()},{"font",Json::Object{{"path",c.font},{"sha256",c.digest}}},
      {"text",c.text},{"raster_width",raster.width},{"raster_height",raster.height},
      {"unclipped_painted_bounds",bounds(c.x+l,c.y+t,c.x+r,c.y+b)},
      {"painted_bounds",bounds(vl,vt,vr,vb)},
      {"safe_overflow_edges",std::move(edges)},{"clipped_edges",std::move(clipped)},
      {"sampling","nearest pixel center; counterclockwise quarter turns; alpha > 0 painted bounds"}};
    auto &metadata = std::get<Json::Object>(c.metadata.value);
    if (!anchor.empty()) metadata["anchor"] = anchor;
    if (subtitle) {
      metadata["size"]=size;
      metadata["wrap_width"]=wrap;
    }
    c.ink={l,t,r,b};
    return c;
#else
    throw Error("unavailable_capability",f,"this build has no pinned text rasterizer");
#endif
}
}

void load_titles(Project &p,SequenceLayout &layout,const Json *placements,const std::string &placement_field,
    std::size_t &total_pixels,bool infer_duration) {
  const Json empty_design = Json::Object{};
  const Json &design = p.document.has("design") ? p.document.at("design") : empty_design;
  validate_design(design);
  const Json::Array no_titles;
  const auto *list=p.document.has("titles") ? std::get_if<Json::Array>(&p.document.at("titles").value) : &no_titles;
  if(!list || list->size()>256) bad("/titles","expected at most 256 titles");
  std::map<std::string,std::pair<int,int>> positions;
  if (placements) {
    const auto *entries=std::get_if<Json::Array>(&placements->value);
    if (!entries || entries->size()>256) bad(placement_field,"expected at most 256 entries");
    for (std::size_t n=0;n<entries->size();++n) {
      const auto &entry=(*entries)[n];
      const auto field=placement_field+"/"+std::to_string(n);
      fields(entry,field,{"title","x","y"});
      const auto id=str(entry.at("title"),field+"/title");
      if (std::none_of(list->begin(),list->end(),[&](const Json &cue) {
        const auto *candidate=cue.has("id") ? std::get_if<std::string>(&cue.at("id").value) : nullptr;
        return candidate && *candidate==id;
      })) bad(field+"/title","unknown title ID");
      const auto x=number(entry.at("x"),field+"/x",-32768,32768);
      const auto y=number(entry.at("y"),field+"/y",-32768,32768);
      if (!positions.try_emplace(id,x,y).second) bad(field+"/title","duplicate title placement");
    }
  }
  if (list->empty()) return;
  std::set<std::string> ids;
  for(auto key:{"assets","tracks","clips"}) for(auto &v:std::get<Json::Array>(p.document.at(key).value)) ids.insert(str(v.at("id"),"/id"));
  for (const auto &attachment:p.subtitles) ids.insert(attachment.id);
  ids.insert(str(p.document.at("id"),"/id"));
  for(std::size_t n=0;n<list->size();++n) {
    const auto f="/titles/"+std::to_string(n);
    const auto &cue=(*list)[n];
    auto v=resolve_title(design,cue,canvas_format(layout),f);
    if (v.has("id") && !ids.insert(str(v.at("id"),f+"/id")).second) bad(f+"/id","IDs must be globally unique");
    auto title=rasterize_title(p,std::move(v),f,layout.width,layout.height,total_pixels,positions,infer_duration);
    if (infer_duration) p.finish=std::max(p.finish,title.end);
    if (cue.has("role")) std::get<Json::Object>(title.metadata.value)["role"]=cue.at("role");
    layout.titles.push_back(std::move(title));
  }
}
Json title_report(const SequenceLayout &layout) {Json::Array out;for(auto &c:layout.titles) out.push_back(c.metadata);return out;}
Json title_explain(const SequenceLayout &layout,Rational t) {Json::Array out;for(auto &c:layout.titles) if(!(t<c.begin) && t<c.end) {
  auto report=c.metadata;if(!c.controls.empty()) std::get<Json::Object>(report.value)["audio_scale"]=title_control(c,t);out.push_back(report);
}return out;}

namespace {
Title rasterize_subtitle(const Project &p,const SubtitleStyle &style,const SubtitleAttachment &attachment,
                        const SubtitleCue &cue,std::size_t &pixels) {
  auto entry=style.style;
  auto &resolved=std::get<Json::Object>(entry.value);
  const auto edit=attachment.caption_overrides.find(cue.id);
  resolved["id"]=cue.id;
  resolved["begin"]=cue.begin.json();
  resolved["end"]=cue.end.json();
  resolved["text"]=(edit!=attachment.caption_overrides.end() && edit->second.text) ? *edit->second.text : cue.text;
  return rasterize_title(p,std::move(entry),style.field,style.width,style.height,pixels,{},false,&cue,&style);
}
}

void load_subtitle_style(const Project &p,SequenceLayout &layout,SequenceBox box,const std::string &role,
    const std::string &field) {
  if (p.subtitles.empty()) bad(field,"a visible subtitle style requires a subtitle attachment");
  const Json empty_design=Json::Object{};
  const auto &design=p.document.has("design") ? p.document.at("design") : empty_design;
  const auto rect=round_layout_edges(box.x,box.y,box.width,box.height);
  SubtitleStyle style{std::move(box),{},rect.x,rect.y,rect.w,rect.h,role,field};
  style.style=resolve_title(design,Json::Object{{"role",role}},canvas_format(layout),field);
  std::get<Json::Object>(style.style.value).try_emplace("anchor","top-center");
  const auto &font=style.style.at("font");
  fields(font,field+"/font",{"path","sha256"});
  const auto path=std::filesystem::path(str(font.at("path"),field+"/font/path"));
  if (path.is_absolute()) bad(field+"/font/path","expected project-relative font asset");
  style.font=(p.project_path.parent_path()/path).lexically_normal().string();
  style.font_digest=str(font.at("sha256"),field+"/font/sha256");
  // Rasterization may occur after the project has opened. Always use the
  // same verified bytes, even if the font path is subsequently replaced.
  auto data=bytes(style.font,field+"/font/path",32*1024*1024);
  if (style.font_digest!=digest_bytes(data.data(),data.size()))
    throw Error("font_digest_mismatch",field+"/font/sha256","font bytes do not match pinned digest");
  style.font_bytes=std::make_shared<const std::vector<std::uint8_t>>(std::move(data));
  std::size_t pixels=0;
  const auto &first=p.subtitles.front();
  const auto sample=rasterize_subtitle(p,style,first,first.srt.cues.front(),pixels);
  const auto &safe=sample.safe;
  style.safe_area={rect.x+safe.left,rect.y+safe.top,rect.x+safe.right,rect.y+safe.bottom};
  style.metadata=sample.metadata;
  layout.subtitles=std::move(style);
}

void validate_subtitle_rasters(const Project &p) {
  for (const auto &layout:p.layouts) {
    if (!layout.subtitles) continue;
    for (const auto &attachment:p.subtitles) for (const auto &cue:attachment.srt.cues) {
      // Check every cue for authoring errors without accumulating its pixels.
      std::size_t pixels=0;
      rasterize_subtitle(p,*layout.subtitles,attachment,cue,pixels);
    }
  }
}

Json subtitle_style_report(const SequenceLayout &layout) {
  if (!layout.subtitles) return Json::Object{{"visible",false}};
  const auto &style=*layout.subtitles;
  const auto &box=style.box;
  const auto &metadata=style.metadata;
  return Json::Object{{"visible",true},{"role",style.role},{"anchor",metadata.at("anchor")},
      {"font",metadata.at("font")},{"size",metadata.at("size")},{"wrap_width",metadata.at("wrap_width")},
      {"box",Json::Object{{"box",box.name},{"x",box.x},{"y",box.y},{"width",box.width},{"height",box.height}}},
      {"safe_area",bounds(style.safe_area)}};
}

namespace {
using SubtitleRasterKey=std::pair<std::size_t,std::size_t>;
using SubtitleRasters=std::map<SubtitleRasterKey,Title>;

struct ActiveSubtitle {
  const SubtitleAttachment &attachment;
  const SequenceClip &clip;
  const SubtitleCue &cue;
  const CaptionOverride *edit;
  Rational begin, end;
  SubtitleRasterKey key;
  const Title *raster=nullptr;
  int x=0, y=0;
};

std::vector<ActiveSubtitle> active_subtitles(const Project &p,const SequenceLayout &layout,Rational tick,SubtitleRasters &rasters) {
  std::vector<ActiveSubtitle> active;
  std::set<SubtitleRasterKey> visible;
  for (const auto &clip:p.clips) {
    if (clip.kind!="video" || !clip.active_at(tick)) continue;
    const auto subtitle=std::find_if(p.subtitles.begin(),p.subtitles.end(),[&](const auto &entry) {
      return entry.asset==clip.asset && entry.stream==clip.stream;
    });
    if (subtitle==p.subtitles.end()) continue;
    const auto source_tick=clip.source_time(tick);
    for (std::size_t i=0;i<subtitle->srt.cues.size();++i) {
      const auto &cue=subtitle->srt.cues[i];
      if (source_tick<cue.begin || !(source_tick<cue.end)) continue;
      const auto begin=std::max(cue.begin,clip.begin),end=std::min(cue.end,clip.end);
      const auto override=subtitle->caption_overrides.find(cue.id);
      const auto *edit=override==subtitle->caption_overrides.end() ? nullptr : &override->second;
      const SubtitleRasterKey key{std::size_t(subtitle-p.subtitles.begin()),i};
      active.push_back({*subtitle,clip,cue,edit,clip.at+(begin-clip.begin),clip.at+(end-clip.begin),key});
      if (layout.subtitles && !(edit && edit->hidden)) visible.insert(key);
    }
  }
  if (!layout.subtitles) return active;
  const auto &style=*layout.subtitles;
  // Keep the active cues only. Unchanged cues are reused during sequential
  // evaluation, and leaving an interval releases its raster before adding more.
  std::erase_if(rasters,[&](const auto &entry) { return !visible.contains(entry.first); });
  std::size_t pixels=0;
  for (const auto &[key,raster]:rasters) pixels+=raster.pixels.size();
  for (const auto &key:visible) if (!rasters.contains(key)) {
    const auto &attachment=p.subtitles[key.first];
    auto raster=rasterize_subtitle(p,style,attachment,attachment.srt.cues[key.second],pixels);
    rasters.emplace(key,std::move(raster));
    if (auto *profile=PlayProfile::active) ++profile->caption_rasterizations;
  }
  if (auto *profile=PlayProfile::active)
    profile->caption_raster_peak_bytes=std::max<std::uint64_t>(profile->caption_raster_peak_bytes,pixels*sizeof(std::uint32_t));
  std::int64_t stack_height=0;
  for (auto &entry:active) {
    const auto found=rasters.find(entry.key);
    if (found==rasters.end()) continue;
    entry.raster=&found->second;
    stack_height+=entry.raster->height;
  }
  const auto safe_height=style.safe_area.bottom-style.safe_area.top;
  std::int64_t offset=0;
  for (auto &entry:active) {
    if (!entry.raster) continue;
    const auto &raster=*entry.raster;
    // Anchor the entire active stack. Keep the role's authored offset.
    const auto individual_shift=(safe_height-raster.height)*raster.anchor_y/2;
    const auto stack_shift=(safe_height-stack_height)*raster.anchor_y/2;
    const auto y=style.y+raster.y-individual_shift+stack_shift+offset;
    offset+=raster.height;
    if (y>=style.safe_area.bottom || y+raster.height<=style.safe_area.top) {
      entry.raster=nullptr;
      continue;
    }
    entry.x=style.x+raster.x;
    entry.y=int(y);
  }
  return active;
}

Json subtitle_ink(const ActiveSubtitle &entry,TextBounds safe) {
  if (!entry.raster) return nullptr;
  const auto &raster=*entry.raster;
  const auto &ink=raster.ink;
  const TextBounds canvas{entry.x+ink.left,entry.y+ink.top,entry.x+ink.right,entry.y+ink.bottom};
  if (canvas.left>=safe.left && canvas.top>=safe.top && canvas.right<=safe.right && canvas.bottom<=safe.bottom)
    return bounds(canvas);
  TextBounds visible{safe.right,safe.bottom,safe.left,safe.top};
  for (int y=std::max(canvas.top,safe.top);y<std::min(canvas.bottom,safe.bottom);++y)
    for (int x=std::max(canvas.left,safe.left);x<std::min(canvas.right,safe.right);++x)
      if (raster.pixels[std::size_t(y-entry.y)*raster.width+(x-entry.x)]>>24) {
        visible.left=std::min(visible.left,x);visible.top=std::min(visible.top,y);
        visible.right=std::max(visible.right,x+1);visible.bottom=std::max(visible.bottom,y+1);
      }
  return bounds(visible);
}

class TitleSource final : public freej_engine::CompositionSource {
  const Project &project_;
  const SequenceLayout &layout_;
  std::shared_ptr<freej_engine::CompositionSource> source_;
  SubtitleRasters caption_rasters_;
  bool transparent_;
  freej_engine::FrameLease paint(const freej_engine::CompositionRequest &r,freej_engine::FrameLease input,
      const std::function<void()> &check) {
    std::shared_ptr<freej_engine::Frame> out;
    const auto overlay=[&](const Title &c,int origin_x,int origin_y,double scale,TextBounds clip) {
      const int width=int(std::ceil(c.width*scale)), height=int(std::ceil(c.height*scale));
      origin_x+=(c.width-width)*c.anchor_x/2;
      origin_y+=(c.height-height)*c.anchor_y/2;
      const int left=std::max(clip.left,origin_x),top=std::max(clip.top,origin_y);
      const int right=std::min(clip.right,origin_x+width),bottom=std::min(clip.bottom,origin_y+height);
      if (right<=left || bottom<=top) return;
      PlayProgress::Phase progress("painting title/subtitle");
      progress.work("rows",bottom-top);
      if (!out) out=std::make_shared<freej_engine::Frame>(*input);
      for(int y=top;y<bottom;++y) {
        if(check && y%64==0) check();
        for(int x=left;x<right;++x) {
          int sx=std::min(c.width-1,int((x-origin_x+0.5)/scale)),sy=std::min(c.height-1,int((y-origin_y+0.5)/scale));
          auto src=c.pixels[std::size_t(sy)*c.width+sx];
          auto &pixel=out->pixels[std::size_t(y)*layout_.width+x];
          if (transparent_) freej_pixels::straight_over(pixel,src);
          else over(pixel,((src&0xffffff)<<8)|(src>>24));
        }
        progress.update(y-top+1);
      }
    };
    for (const auto &c:layout_.titles) {
      if (r.begin<c.begin || !(r.begin<c.end)) continue;
      overlay(c,c.x,c.y,title_control(c,r.begin),{0,0,layout_.width,layout_.height});
    }
    if (layout_.subtitles) for (const auto &entry:active_subtitles(project_,layout_,r.begin,caption_rasters_))
      if (entry.raster) overlay(*entry.raster,entry.x,entry.y,1,layout_.subtitles->safe_area);
    return out ? out : input;
  }
public:
  TitleSource(const Project &p,const SequenceLayout &layout,std::shared_ptr<freej_engine::CompositionSource> source,
      bool transparent)
    :project_(p),layout_(layout),source_(std::move(source)),transparent_(transparent) {}
  freej_engine::SourceSnapshot resolve(const freej_engine::CompositionRequest &r) override {return source_->resolve(r);}
  freej_engine::FrameLease prepare(const freej_engine::CompositionRequest &r,const freej_engine::SourceSnapshot &s) override {
    return paint(r,source_->prepare(r,s),{});
  }
  freej_engine::FrameLease prepare(const freej_engine::CompositionRequest &r,const freej_engine::SourceSnapshot &s,const freej_engine::Preparation &c) override {
    c.checkpoint();return paint(r,source_->prepare(r,s,c),[&]{c.checkpoint();});
  }
  freej_engine::PreparedAudio audio(const freej_engine::CompositionRequest &r,const freej_engine::SourceSnapshot &s,const freej_engine::Preparation &c) override {return source_->audio(r,s,c);}
  void reset(const freej_engine::Preparation &c) override {source_->reset(c);}
  bool stateful() const override {return source_->stateful();}
  freej_engine::MissingPicture missing(freej_engine::SourceSnapshot::Availability a) const override {return source_->missing(a);}
};
}
Json subtitle_explain(const Project &p,const SequenceLayout &layout,Rational tick) {
  Json::Array entries;
  SubtitleRasters rasters;
  for (const auto &entry:active_subtitles(p,layout,tick,rasters)) {
    const auto box=layout.subtitles ? subtitle_style_report(layout).at("box") : Json();
    const bool visible=layout.subtitles && !(entry.edit && entry.edit->hidden);
    Json::Object report{{"attachment",entry.attachment.id},{"clip",entry.clip.id},
        {"source",entry.attachment.source_json()},{"cue",entry.cue.json()},
        {"begin",entry.begin.json()},{"end",entry.end.json()},{"visible",visible},{"box",box},
        {"painted_bounds",visible ? subtitle_ink(entry,layout.subtitles->safe_area) : Json()}};
    if (entry.edit)
      report["caption"]=Json::Object{{"text",entry.edit->text.value_or(entry.cue.text)},{"hidden",entry.edit->hidden}};
    entries.emplace_back(std::move(report));
  }
  return entries;
}
std::shared_ptr<freej_engine::CompositionSource> title_source(const Project &p,const SequenceLayout &layout,
    std::shared_ptr<freej_engine::CompositionSource> source,bool transparent) {
  if (layout.titles.empty() && !layout.subtitles) return source;
  return std::make_shared<TitleSource>(p,layout,std::move(source),transparent);
}

Json SubtitleCue::json() const {
  return Json::Object{{"id",id},{"begin",begin.json()},{"end",end.json()},{"text",text}};
}

SrtFile read_srt(const std::filesystem::path &path,const std::string &field) {
  const auto data=bytes(path,field,4*1024*1024,"invalid_request");
  std::string text(data.begin(),data.end());
  if(text.compare(0,3,"\xef\xbb\xbf")==0) text.erase(0,3);
  // Normalize CRLF, reject stray CR and unsupported SRT settings instead of guessing.
  for(std::size_t at=0;(at=text.find("\r\n",at))!=std::string::npos;) text.replace(at,2,"\n");
  if(text.find('\r')!=std::string::npos) bad(field,"stray carriage return");
  std::istringstream input(text);std::string line;std::set<std::string> ids;
  SrtFile result;
  std::regex clock("^([0-9]{2,6}):([0-5][0-9]):([0-5][0-9]),([0-9]{3}) --> ([0-9]{2,6}):([0-5][0-9]):([0-5][0-9]),([0-9]{3})$");
  std::regex ordinal("^[1-9][0-9]{0,8}$");
  while(std::getline(input,line)) {
    if(line.empty()) continue;
    if(!std::regex_match(line,ordinal)) bad(field,"expected positive numeric cue ID");
    auto id="srt-"+line;if(!ids.insert(id).second) bad(field,"duplicate cue ID");
    if(!std::getline(input,line)) bad(field,"missing cue time");std::smatch m;
    if(!std::regex_match(line,m,clock)) bad(field,"expected exact HH:MM:SS,mmm --> HH:MM:SS,mmm");
    auto stamp=[&](int i) {
      const auto milliseconds=std::stoll(m[i])*3600000+std::stoi(m[i+1])*60000+std::stoi(m[i+2])*1000+std::stoi(m[i+3]);
      return Rational(milliseconds)*srt_time_base;
    };
    auto begin=stamp(1),end=stamp(5);if(!(begin<end)) bad(field,"cue must have a nonempty half-open interval");
    std::string content;while(std::getline(input,line) && !line.empty()) {if(!content.empty()) content+='\n';content+=line;}
    if(content.empty() || content.size()>16384) bad(field,"expected a cue of 1..16384 UTF-8 bytes");
    if(result.cues.size()>=srt_cue_limit)
      bad(field,"SRT exceeds "+std::to_string(srt_cue_limit)+" cues");
    // The strict JSON reader validates UTF-8 independently of the chosen font.
    try { content=str(Json::parse(Json(content).dump()),field); }
    catch (Error &e) { if (field!="/srt") e.field=field; throw; }
    result.cues.push_back({std::move(id),std::move(content),begin,end});
  }
  if(result.cues.empty()) bad(field,"no subtitle cues");
  result.digest=digest_bytes(data.data(),data.size());
  return result;
}

Json import_srt(const std::filesystem::path &path) {
  const auto srt=read_srt(path,"/srt");
  Json::Array cues;
  for (const auto &cue:srt.cues) cues.push_back(cue.json());
  return Json::Object{{"ok",true},{"source_sha256",srt.digest},{"cues",std::move(cues)}};
}
}
