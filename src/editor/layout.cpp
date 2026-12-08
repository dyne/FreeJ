#include "layout.h"
#include <layout_fit.h>
#include "title_design.h"
#include "../../lib/clay/clay.h"
#include <SDL3_image/SDL_image.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string_view>
#include <mutex>
#include <unistd.h>

namespace freej_edit {
namespace {
[[noreturn]] void fail(const std::string &field, const std::string &message) {
  throw Error("invalid_request", field.starts_with('/') ? field : "/"+field, message);
}
const std::string &str(const Json &v, const std::string &field) {
  auto s = std::get_if<std::string>(&v.value);
  if (!s || s->find('\0') != std::string::npos) fail(field, "expected a string without NUL");
  return *s;
}
int number(const Json &obj, const char *key, int def, int min, int max) {
  if (!obj.has(key)) return def;
  auto n = std::get_if<int64_t>(&obj.at(key).value);
  if (!n || *n < min || *n > max) fail(key, "integer outside supported range");
  return int(*n);
}
template<typename T> T choice(const Json &v, const char *key, T def,
                             std::initializer_list<std::pair<const char *, T>> options) {
  if (!v.has(key)) return def;
  const auto &s = str(v.at(key), key);
  for (auto [name, value] : options) if (s == name) return value;
  fail(key, "unknown value: " + s);
}
void fields(const Json &v, const std::string &path, std::initializer_list<std::string_view> keys) {
  auto *object=std::get_if<Json::Object>(&v.value);
  if (!object) fail(path,"expected object");
  for (const auto &[key,value]:*object)
    if (std::find(keys.begin(),keys.end(),key)==keys.end()) fail(path+"/"+key,"unknown layout field");
}
Clay_String slice(const std::string &s) { return {false, int32_t(s.size()), s.data()}; }
Clay_Color color(const Json &node, const char *key, Clay_Color fallback) {
  if (!node.has(key)) return fallback;
  auto &s = str(node.at(key), key);
  if (s.size()!=9 || s[0]!='#' || s.find_first_not_of("0123456789abcdefABCDEF",1)!=s.npos)
    fail(key, "expected #RRGGBBAA");
  auto channel = [&](int pos) { return float(std::stoi(s.substr(pos,2),nullptr,16)); };
  return {channel(1),channel(3),channel(5),channel(7)};
}
Clay_SizingAxis axis(const Json &n, const char *key, bool grow) {
  if (n.has(key) && std::holds_alternative<int64_t>(n.at(key).value)) {
    float size = number(n,key,0,0,4096);
    return CLAY_SIZING_FIXED(size);
  }
  return choice(n,key,grow,{{"grow",true},{"fit",false}}) ? CLAY_SIZING_GROW() : CLAY_SIZING_FIT();
}
LayoutSurface surface(SDL_Surface *p) {
  if (!p) fail("surface", SDL_GetError());
  return {p, SDL_DestroySurface};
}
SDL_Color rgba(Clay_Color c) { return {Uint8(c.r),Uint8(c.g),Uint8(c.b),Uint8(c.a)}; }

// Both the cached layer and exported PNG use straight alpha, including when a
// translucent glyph overlaps a translucent plate on an otherwise empty canvas.
void paint(SDL_Surface *dst, SDL_Rect box, SDL_Color fill, SDL_Surface *src = nullptr) {
  SDL_Rect canvas{0,0,dst->w,dst->h}, clipped;
  if (!SDL_GetRectIntersection(&canvas,&box,&clipped)) return;
  for (int y=clipped.y; y<clipped.y+clipped.h; ++y) {
    auto *d=static_cast<Uint8 *>(dst->pixels)+y*dst->pitch+4*clipped.x;
    const auto *s=src ? static_cast<Uint8 *>(src->pixels)+(y-box.y)*src->pitch+4*(clipped.x-box.x) : nullptr;
    for (int x=0; x<clipped.w; ++x, d+=4) {
      SDL_Color c=fill;
      if (s) { c={s[0],s[1],s[2],s[3]}; s+=4; }
      if (!c.a) continue;
      if (c.a==255 || !d[3]) { d[0]=c.r; d[1]=c.g; d[2]=c.b; d[3]=c.a; continue; }
      int bottom=d[3]*(255-c.a), top=c.a*255, sum=top+bottom;
      auto mix=[&](int a,int b){return Uint8((a*top+b*bottom+sum/2)/sum);};
      d[0]=mix(c.r,d[0]); d[1]=mix(c.g,d[1]); d[2]=mix(c.b,d[2]); d[3]=(sum+127)/255;
    }
  }
}

struct Node {
  Clay_ElementId id{};
  TTF_Font *font=nullptr;
  SDL_Surface *image=nullptr;
  bool cover=true;
  int lines=0;
};
struct Scene {
  const Json &design;
  std::filesystem::path dir;
  std::string font_path, format;
  bool render_pixels;
  ReviewInputs *review_inputs;
  std::map<std::string,Node> nodes;
  std::map<int,std::unique_ptr<TTF_Font,decltype(&TTF_CloseFont)>> fonts;
  std::map<std::string,LayoutSurface> images;
  bool clay_error=false, measure_error=false;

  std::filesystem::path input(const std::string &name,const std::filesystem::path &path,const std::string &field) {
    if (!review_inputs) return path;
    try {
      auto &file=(*review_inputs)[name];
      if (!file) file=std::make_shared<ReviewInput>(path);
      return file->opened_path();
    } catch (const Error &) {
      fail(field,"could not open "+path.filename().string());
    }
  }

  TTF_Font *font(int size) {
    if (!fonts.contains(size)) {
      if (font_path.empty()) fail("font","text requires a scene font path");
      auto *f=TTF_OpenFont(input("font",dir/font_path,"font").c_str(),float(size));
      if (!f) fail("font",SDL_GetError());
      fonts.emplace(size,decltype(fonts)::mapped_type(f,TTF_CloseFont));
    }
    return fonts.at(size).get();
  }
  void declare(const Json &n, int depth) {
    if (depth>32 || nodes.size()>=512) fail("root","layout exceeds 32 levels or 512 nodes");
    auto &id=str(n.at("id"),"id");
    if (id.empty() || !nodes.try_emplace(id).second) fail("id","expected unique, nonempty node ID: "+id);
    auto &node=nodes.at(id);
    Clay_ElementDeclaration e{};
    e.id=node.id=Clay_GetElementId(slice(id));
    fields(n,id,{"id","width","height","direction","gap","padding","align","vertical",
                 "role","size","foreground","background","overlay","text","image","imageFit","children"});
    Json::Object cue;
    for (auto key:{"role","size","foreground","background","align","padding"})
      if (n.has(key)) cue.emplace(key,n.at(key));
    auto style=resolve_title(design,cue,format,id);
    auto &l=e.layout;
    l.sizing={axis(n,"width",true),axis(n,"height",depth==0)};
    l.layoutDirection=choice(n,"direction",CLAY_TOP_TO_BOTTOM,{{"row",CLAY_LEFT_TO_RIGHT},{"column",CLAY_TOP_TO_BOTTOM}});
    l.childGap=number(n,"gap",0,0,4096);
    auto pad=uint16_t(number(style,"padding",0,0,4096));
    l.padding={pad,pad,pad,pad};
    l.childAlignment.x=choice(style,"align",CLAY_ALIGN_X_LEFT,{{"left",CLAY_ALIGN_X_LEFT},{"center",CLAY_ALIGN_X_CENTER},{"right",CLAY_ALIGN_X_RIGHT}});
    l.childAlignment.y=choice(n,"vertical",CLAY_ALIGN_Y_TOP,{{"top",CLAY_ALIGN_Y_TOP},{"center",CLAY_ALIGN_Y_CENTER},{"bottom",CLAY_ALIGN_Y_BOTTOM}});
    e.backgroundColor=color(style,"background",{});
    if (n.has("overlay")) {
      const auto &o=n.at("overlay");
      if (!depth || !std::holds_alternative<Json::Object>(o.value)) fail("overlay","expected overlay object on a child");
      fields(o,id+"/overlay",{"anchor","x","y","z"});
      auto point=choice(o,"anchor",CLAY_ATTACH_POINT_LEFT_TOP,{{"top-left",CLAY_ATTACH_POINT_LEFT_TOP},
        {"top-center",CLAY_ATTACH_POINT_CENTER_TOP},{"top-right",CLAY_ATTACH_POINT_RIGHT_TOP},
        {"center-left",CLAY_ATTACH_POINT_LEFT_CENTER},{"center",CLAY_ATTACH_POINT_CENTER_CENTER},
        {"center-right",CLAY_ATTACH_POINT_RIGHT_CENTER},{"bottom-left",CLAY_ATTACH_POINT_LEFT_BOTTOM},
        {"bottom-center",CLAY_ATTACH_POINT_CENTER_BOTTOM},{"bottom-right",CLAY_ATTACH_POINT_RIGHT_BOTTOM}});
      e.floating.attachTo=CLAY_ATTACH_TO_PARENT;
      e.floating.attachPoints={point,point};
      e.floating.offset={float(number(o,"x",0,-4096,4096)),float(number(o,"y",0,-4096,4096))};
      e.floating.zIndex=number(o,"z",1,1,32767);
    }
    if (int(n.has("image"))+int(n.has("text"))+int(n.has("children"))>1)
      fail(id,"choose one of image, text or children");
    if (n.has("image")) {
      auto &file=str(n.at("image"),"image");
      if (render_pixels && !images.contains(file)) {
        const auto original=dir/file;
        SDL_Surface *image=nullptr;
        if (review_inputs) {
          const auto opened=input("image:"+file,original,id+"/image");
          const auto ext=original.extension().string();
          auto *stream=SDL_IOFromFile(opened.c_str(),"rb");
          if (stream) image=IMG_LoadTyped_IO(stream,true,ext.empty() ? nullptr : ext.c_str()+1);
        } else image=IMG_Load(original.c_str());
        if (!image) fail(id+"/image","could not load "+file+": "+SDL_GetError());
        images.emplace(file,surface(image));
      }
      if (render_pixels) node.image=images.at(file).get();
      node.cover=choice(n,"imageFit",true,{{"cover",true},{"contain",false}});
      e.image.imageData=&node;
    }
    Clay__OpenElement();
    Clay__ConfigureOpenElement(e);
    if (n.has("text")) {
      auto &t=str(n.at("text"),"text");
      if (t.size()>16384) fail(id+"/text","text exceeds 16384 UTF-8 bytes");
      Clay_TextElementConfig cfg{};
      cfg.fontSize=number(style,"size",24,1,512);
      node.font=font(cfg.fontSize);
      cfg.textColor=color(style,"foreground",{255,255,255,255});
      cfg.textAlignment=choice(style,"align",CLAY_TEXT_ALIGN_LEFT,{{"left",CLAY_TEXT_ALIGN_LEFT},{"center",CLAY_TEXT_ALIGN_CENTER},{"right",CLAY_TEXT_ALIGN_RIGHT}});
      cfg.userData=&node;
      if (!t.empty()) Clay__OpenTextElement(slice(t),Clay__StoreTextElementConfig(cfg));
    } else if (n.has("children")) {
      auto children=std::get_if<Json::Array>(&n.at("children").value);
      if (!children) fail(id,"children must be an array");
      for (const auto &child:*children) declare(child,depth+1);
    }
    Clay__CloseElement();
  }
};

Clay_Dimensions measure(Clay_StringSlice t, Clay_TextElementConfig *cfg, void *data) {
  auto *f=static_cast<Node *>(cfg->userData)->font;
  int w=0,h=TTF_GetFontHeight(f);
  if (t.length && !TTF_GetStringSize(f,t.chars,t.length,&w,&h)) static_cast<Scene *>(data)->measure_error=true;
  return {float(w),float(h)};
}
void picture(SDL_Surface *dst, SDL_Rect box, const Node &n) {
  SDL_Rect crop{0,0,n.image->w,n.image->h};
  fit_layout_rects(crop,box,n.cover ? LayoutFit::cover : LayoutFit::contain);
  if (box.w>4096 || box.h>4096) fail("image","image slot exceeds maximum raster size");
  auto scaled=surface(SDL_CreateSurface(box.w,box.h,SDL_PIXELFORMAT_RGBA32));
  if (!SDL_SetSurfaceBlendMode(n.image,SDL_BLENDMODE_NONE) ||
      !SDL_BlitSurfaceScaled(n.image,&crop,scaled.get(),nullptr,SDL_SCALEMODE_LINEAR)) fail("image",SDL_GetError());
  paint(dst,box,{},scaled.get());
}
} // namespace

LayoutFrame shape_layout(const Json &doc,const std::filesystem::path &dir,bool render_pixels,ReviewInputs *review_inputs) {
  fields(doc,"/",{"width","height","font","design","root"});
  int w=number(doc,"width",0,1,4096), h=number(doc,"height",0,1,4096);
  if (!w || !h) fail("canvas","width and height are required");
  static std::mutex mutex;
  std::lock_guard lock(mutex);
  if (!TTF_Init()) fail("font",SDL_GetError());
  struct TtfScope { ~TtfScope(){ TTF_Quit(); } } ttf;
  const Json empty=Json::Object{};
  const auto &design=doc.has("design") ? doc.at("design") : empty;
  validate_design(design);
  Scene state{design,dir,doc.has("font") ? str(doc.at("font"),"font") : "",
      w>h?"landscape":w<h?"portrait":"square",render_pixels,review_inputs};
  std::vector<char> memory(Clay_MinMemorySize());
  auto *ctx=Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(memory.size(),memory.data()),
    {float(w),float(h)},{[](Clay_ErrorData err){static_cast<Scene *>(err.userData)->clay_error=true;},&state});
  struct Reset { ~Reset(){Clay_SetCurrentContext(nullptr);} } reset;
  if (!ctx || state.clay_error) fail("root","could not initialize Clay");
  Clay_SetMeasureTextFunction(measure,&state);
  Clay_BeginLayout();
  state.declare(doc.at("root"),0);
  auto commands=Clay_EndLayout();
  if (state.clay_error || state.measure_error) fail("root","Clay layout or font measurement failed");
  LayoutSurface pixels{nullptr,SDL_DestroySurface};
  if (render_pixels) pixels=surface(SDL_CreateSurface(w,h,SDL_PIXELFORMAT_RGBA32));
  for (int i=0;i<commands.length;++i) {
    auto &cmd=*Clay_RenderCommandArray_Get(&commands,i);
    auto b=cmd.boundingBox;
    SDL_Rect box=round_layout_edges(b.x,b.y,b.width,b.height);
    if (box.w<=0 || box.h<=0) continue;
    if (cmd.commandType==CLAY_RENDER_COMMAND_TYPE_TEXT) ++static_cast<Node *>(cmd.userData)->lines;
    if (!render_pixels) continue;
    if (cmd.commandType==CLAY_RENDER_COMMAND_TYPE_RECTANGLE) paint(pixels.get(),box,rgba(cmd.renderData.rectangle.backgroundColor));
    else if (cmd.commandType==CLAY_RENDER_COMMAND_TYPE_IMAGE) {
      paint(pixels.get(),box,rgba(cmd.renderData.image.backgroundColor));
      picture(pixels.get(),box,*static_cast<Node *>(cmd.renderData.image.imageData));
    } else if (cmd.commandType==CLAY_RENDER_COMMAND_TYPE_TEXT) {
      auto &node=*static_cast<Node *>(cmd.userData);
      auto &t=cmd.renderData.text;
      if (!t.stringContents.length || !t.textColor.a) continue;
      if (box.w>16384 || int64_t(box.w)*box.h>16*1024*1024)
        fail("text","line exceeds maximum glyph raster size");
      auto glyph=surface(TTF_RenderText_Blended(node.font,t.stringContents.chars,t.stringContents.length,rgba(t.textColor)));
      auto rgb=surface(SDL_ConvertSurface(glyph.get(),SDL_PIXELFORMAT_RGBA32));
      paint(pixels.get(),{box.x,box.y,rgb->w,rgb->h},{},rgb.get());
    }
  }
  Json::Object boxes;
  for (auto &[id,node]:state.nodes) {
    auto data=Clay_GetElementData(node.id);
    if (!data.found) fail(id,"Clay could not resolve this node");
    auto b=data.boundingBox;
    boxes[id]=Json::Object{{"x",b.x},{"y",b.y},{"width",b.width},{"height",b.height},{"lines",node.lines}};
  }
  std::vector<std::filesystem::path> assets;
  if (!state.fonts.empty()) assets.push_back(dir/state.font_path);
  for (const auto &[file,image]:state.images) assets.push_back(dir/file);
  return {std::move(pixels),Json::Object{{"ok",true},{"width",w},{"height",h},{"boxes",std::move(boxes)}},std::move(assets)};
}

void save_layout(const LayoutFrame &frame, const std::string &path) {
  auto io=std::unique_ptr<SDL_IOStream,decltype(&SDL_CloseIO)>(SDL_IOFromDynamicMem(),SDL_CloseIO);
  if (!io || !IMG_SavePNG_IO(frame.surface.get(),io.get(),false)) fail("output",SDL_GetError());
  auto size=SDL_GetIOSize(io.get());
  auto data=SDL_GetPointerProperty(SDL_GetIOProperties(io.get()),SDL_PROP_IOSTREAM_DYNAMIC_MEMORY_POINTER,nullptr);
  if (!data || size<=0) fail("output","empty PNG stream");
  std::string tmp=path+".XXXXXX";
  int fd=mkstemp(tmp.data());
  if (fd<0) fail("output","cannot create PNG beside destination");
  struct Cleanup { const char *path; ~Cleanup(){unlink(path);} } cleanup{tmp.c_str()};
  FILE *file=fdopen(fd,"wb");
  if (!file) { close(fd); fail("output","cannot open PNG stream"); }
  bool complete=fwrite(data,1,size_t(size),file)==size_t(size);
  if (fclose(file)!=0 || !complete) fail("output","could not write complete PNG");
  if (link(tmp.c_str(),path.c_str())!=0) fail("output","cannot publish PNG to a new path");
}
}
