#include "boundaries.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <set>

namespace freej_edit {
namespace {
[[noreturn]] void bad(const std::string &field,const std::string &message) {throw Error("invalid_request",field,message);}
void fields(const Json &v,const std::string &field,std::initializer_list<const char *> names) {
  auto o=std::get_if<Json::Object>(&v.value);if(!o) bad(field,"expected object");
  for(auto &[key,value]:*o) if(std::none_of(names.begin(),names.end(),[&](auto n){return key==n;})) bad(field+"/"+key,"unknown field");
}
double number(const Json &v,const std::string &field,double low,double high) {
  double n;
  if(auto x=std::get_if<double>(&v.value)) n=*x;
  else if(auto x=std::get_if<std::int64_t>(&v.value)) n=*x;
  else bad(field,"expected number");
  if(!std::isfinite(n) || n<low || high<n) bad(field,"number outside permitted domain");return n;
}
Rational time(const Json &v,const std::string &field) {
  fields(v,field,{"num","den"});auto n=std::get_if<std::int64_t>(&v.at("num").value),d=std::get_if<std::int64_t>(&v.at("den").value);
  if(!n || !d || *n<0 || *d<1) bad(field,"expected nonnegative rational source time");return {*n,*d};
}
Json read(const std::filesystem::path &path) {
  if(path.empty()) return Json::Object{};
  std::ifstream in(path,std::ios::binary);if(!in) bad("/settings","cannot open JSON input");
  std::string bytes;char c;while(in.get(c)) {if(bytes.size()>=1024*1024) bad("/settings","JSON input exceeds 1 MiB");bytes+=c;}
  if(!in.eof()) bad("/settings","cannot read complete JSON input");return Json::parse(bytes);
}
double distance(const std::vector<double> &a,const std::vector<double> &b) {
  double sum=0;for(std::size_t i=0;i<a.size();++i) sum+=std::abs(a[i]-b[i]);return sum/a.size();
}
struct Picture {std::vector<double> pixels;double luma=0,change=0;Json metadata;};
struct Sound {Rational begin,end;double rms=0,peak=0;};
}

Json boundary_index(const Project &p,const std::string &id,const Json &requested,const Json &words,bool map) {
  fields(requested,"/settings",{"black_luma","cut_change","fade_step","persistence","hop_ms","quiet_max","quiet_ratio","transient_rise","active_picture"});
  auto setting=[&](const char *key,double fallback,double low,double high) {
    return requested.has(key) ? number(requested.at(key),std::string("/settings/")+key,low,high):fallback;
  };
  const double black=setting("black_luma",0.025,0,0.2),cut=setting("cut_change",0.25,0.05,1),
    fade=setting("fade_step",0.005,0.001,0.1),quiet_max=setting("quiet_max",0.02,0.00001,0.1),
    quiet_ratio=setting("quiet_ratio",2,1,8),transient=setting("transient_rise",0.1,0.001,1);
  auto integral=[&](const char *key,int fallback,int low,int high) {
    double n=setting(key,fallback,low,high);if(n!=std::floor(n)) bad(std::string("/settings/")+key,"expected integer");return int(n);
  };
  int persistence=integral("persistence",3,2,20),hop_ms=integral("hop_ms",20,1,100);
  MediaInfo source;std::vector<FrameStamp> frames;int video=-1,audio=-1;Rational begin,end,at,delay;
  if(p.sequence) {
    auto c=std::find_if(p.clips.begin(),p.clips.end(),[&](auto &c){return c.id==id;});
    if(c==p.clips.end()) bad("/clip","unknown stable clip ID");
    source=c->source;begin=c->begin;end=c->end;at=c->at;
    if(c->kind=="video") {video=c->stream;frames=c->video_frames();}
    else {
      audio=c->stream;
      auto t=std::find_if(p.audio_tracks.begin(),p.audio_tracks.end(),[&](auto &t){return t.id==c->track;});
      if(t!=p.audio_tracks.end()) {delay=t->delay;at=at+delay;}
    }
  } else {
    if(id!=p.clip_id) bad("/clip","unknown stable clip ID");
    source=p.source;video=p.video_stream;audio=p.audio_stream;frames=p.frames;begin=p.begin;end=p.finish;
  }
  // Analyze the source, including handles. Mapping only exposes the selected intersection.
  Rational source_begin=begin,source_end=end;
  if(video>=0 && !frames.empty()) {source_begin=frames.front().begin;source_end=frames.back().end;}
  if(Rational(120)<source_end-source_begin || frames.size()>2000)
    throw Error("unavailable_capability","/boundaries","source index is bounded to 120 seconds and 2000 pictures");
  Json::Array events,points,acoustic,uncertainty,cues;
  std::map<std::string,std::int64_t> incomplete_runs;
  auto event=[&](const std::string &kind,Rational a,Rational b,Json evidence,bool recommend) {
    Json::Object e{{"kind",kind},{"begin",a.json()},{"end",b.json()},{"evidence",evidence},{"recommendation",recommend}};
    if(map) {
      auto x=a<begin ? begin:a,y=end<b ? end:b;
      bool visible=a==b ? !(a<begin) && !(end<a) : x<y;
      e["sequence"]=visible ? Json(Json::Object{{"begin",(at+x-begin).json()},{"end",(at+y-begin).json()},
        {"clipped",a<begin || end<b}}):Json();
    }
    events.emplace_back(std::move(e));
  };
  Json video_report=nullptr,audio_report=nullptr;
  if(video>=0) {
    std::vector<Picture> pictures;std::vector<double> maxima(32*32,0);Json::Array metadata;
    int width=0,height=0;
    read_measurement_pictures(source.path,video,frames,[&](const FrameStamp &stamp,const VideoPicture &image) {
      if(width && (width!=image.width || height!=image.height))
        throw Error("unavailable_capability","/boundaries/video","changing source dimensions need separate indexes");
      width=image.width;height=image.height;
      int x=0,y=0,w=width,h=height;
      if(requested.has("active_picture")) {
        auto &r=requested.at("active_picture");fields(r,"/settings/active_picture",{"x","y","width","height"});
        auto coord=[&](const char *key,int low,int high) {double n=number(r.at(key),std::string("/settings/active_picture/")+key,low,high);
          if(n!=std::floor(n)) bad("/settings/active_picture","expected integer coordinates");return int(n);};
        x=coord("x",0,width-1);y=coord("y",0,height-1);w=coord("width",1,width-x);h=coord("height",1,height-y);
      }
      Picture pic;pic.metadata=image.measurement_metadata;
      for(int row=0;row<32;++row) for(int col=0;col<32;++col) {
        int sx=x+std::min(w-1,(2*col+1)*w/64),sy=y+std::min(h-1,(2*row+1)*h/64);
        auto offset=(std::size_t(sy)*width+sx)*3;
        double luma=(0.2126*image.rgb[offset]+0.7152*image.rgb[offset+1]+0.0722*image.rgb[offset+2])/255;
        pic.pixels.push_back(luma);maxima[row*32+col]=std::max(maxima[row*32+col],luma);
      }
      if(metadata.empty() || metadata.back().at("metadata").dump()!=pic.metadata.dump())
        metadata.emplace_back(Json::Object{{"frame",stamp.index},{"metadata",pic.metadata}});
      pictures.push_back(std::move(pic));
    });
    // Exclude only borders that remain black for the entire source, never a transient dark picture.
    int left=0,right=32,top=0,bottom=32;
    auto row_black=[&](int row){for(int c=0;c<32;++c) if(maxima[row*32+c]>black) return false;return true;};
    auto col_black=[&](int col){for(int r=0;r<32;++r) if(maxima[r*32+col]>black) return false;return true;};
    if(!requested.has("active_picture")) {
      while(top<31 && row_black(top)) ++top;while(bottom>top+1 && row_black(bottom-1)) --bottom;
      while(left<31 && col_black(left)) ++left;while(right>left+1 && col_black(right-1)) --right;
      if(top>=bottom-1 || left>=right-1) {top=left=0;right=bottom=32;uncertainty.emplace_back("no illuminated active-picture evidence");}
    }
    for(std::size_t i=0;i<pictures.size();++i) {
      std::vector<double> active;for(int r=top;r<bottom;++r) for(int c=left;c<right;++c) active.push_back(pictures[i].pixels[r*32+c]);
      auto &pic=pictures[i];pic.pixels=std::move(active);
      for(auto n:pic.pixels) pic.luma+=n;pic.luma/=pic.pixels.size();
      if(i) pic.change=distance(pic.pixels,pictures[i-1].pixels);
      points.emplace_back(Json::Object{{"frame",frames[i].index},{"pts",frames[i].pts},{"time_base",frames[i].time_base.json()},
        {"begin",frames[i].begin.json()},{"end",frames[i].end.json()},{"luma",pic.luma},{"adjacent_change",pic.change}});
    }
    if(pictures.size()<std::size_t(2*persistence+1)) uncertainty.emplace_back("too few pictures for persistent shot decisions");
    for(std::size_t i=persistence;i+persistence<=pictures.size();++i) {
      if(pictures[i].change<cut) continue;
      bool stable=true;
      for(int n=1;n<persistence;++n)
        if(pictures[i-n].change>=cut/2 || pictures[i+n].change>=cut/2) stable=false;
      // Persistence on both sides rejects a flash and its immediate return.
      if(stable) event("hard_cut",frames[i].begin,frames[i].begin,
        Json::Object{{"change",pictures[i].change},{"persistent_pictures",persistence}},true);
    }
    for(std::size_t i=0;i<pictures.size();) {
      if(pictures[i].luma>black) {++i;continue;}
      auto first=i;while(i<pictures.size() && pictures[i].luma<=black) ++i;
      if(i-first>=std::size_t(persistence)) {
        event("black",frames[first].begin,frames[i-1].end,Json::Object{{"pictures",std::int64_t(i-first)},{"threshold",black}},true);
        if(i<pictures.size()) event("picture_return",frames[i].begin,frames[i].begin,Json::Object{{"luma",pictures[i].luma}},true);
      } else event("brief_dark",frames[first].begin,frames[i-1].end,Json::Object{{"pictures",std::int64_t(i-first)}},false);
    }
    for(std::size_t i=1;i<pictures.size();) {
      double delta=pictures[i].luma-pictures[i-1].luma;
      if(std::abs(delta)<fade || pictures[i].change>=cut) {++i;continue;}
      int direction=delta>0 ? 1:-1;auto first=i-1;
      while(i<pictures.size()) {
        auto d=pictures[i].luma-pictures[i-1].luma;
        if(direction*d<fade || pictures[i].change>=cut) break;++i;
      }
      if(i-first>=std::size_t(persistence+1)) {
        const auto last=i-1;int held=1;
        while(held<persistence && last+held<pictures.size() &&
            std::abs(pictures[last+held].luma-pictures[last].luma)<fade && pictures[last+held].change<cut/2) ++held;
        bool completed=held==persistence;
        std::string termination="stable_endpoint";
        if(!completed) {
          if(i==pictures.size()) termination="source_end";
          else if(pictures[i].change>=cut) termination="hard_change";
          else if(direction*(pictures[i].luma-pictures[last].luma)<-fade) termination="direction_change";
          else termination="insufficient_hold";
        }
        const std::string kind=direction<0 ? "fade_out":"fade_in";
        event(kind,frames[first].begin,frames[last].begin,
          Json::Object{{"luma_start",pictures[first].luma},{"luma_end",pictures[last].luma},{"steps",std::int64_t(i-first-1)},
            {"completed",completed},{"termination",termination},{"hold_pictures",held},{"required_hold_pictures",persistence},
            {"observed_until",frames[last+held-1].end.json()}},completed);
        if(!completed) ++incomplete_runs["incomplete "+kind+": "+termination];
      }
    }
    video_report=Json::Object{{"stream",video},{"points",points},{"metadata_changes",metadata},
      {"measurement_reader",Json::Object{{"mode","linear indexed presentation order"},{"decode_passes",1},
        {"decoded_pictures",std::int64_t(pictures.size())},{"verified_pts_and_time_base",true}}},
      {"active_grid",Json::Object{{"left",left},{"top",top},{"right",right},{"bottom",bottom},{"size",32}}},
      {"active_picture",requested.has("active_picture") ? requested.at("active_picture"):Json()},
      {"measurement","SDR code-value Rec.709 RGB luma; stable black borders excluded; no semantic shot classification"}};
  } else uncertainty.emplace_back("no selected video stream");
  if(audio>=0) {
    auto pcm=read_audio(source.path,audio,source_begin,source_end);std::vector<Sound> sound;
    int rate=0,channels=0;std::int64_t hop=0;Rational origin;std::vector<float> samples;bool discontinuity=false;
    for(auto &b:pcm.blocks) {
      if(!rate) {rate=b.sample_rate;channels=b.channels;origin=b.begin;hop=std::max(1,rate*hop_ms/1000);}
      if(b.sample_rate!=rate || b.channels!=channels)
        throw Error("unavailable_capability","/boundaries/audio","changing PCM layout needs separate indexes");
      auto expected=origin+Rational(samples.size()/channels,rate);
      if(!(expected==b.begin)) discontinuity=true;
      samples.insert(samples.end(),b.samples.begin(),b.samples.end());
    }
    if(discontinuity) {uncertainty.emplace_back("discontinuous audio sample clock; acoustic recommendations withheld");}
    else if(rate) {
      auto count=std::int64_t(samples.size()/channels);
      for(std::int64_t first=0;first+hop<=count;first+=hop) {
        Sound s{origin+Rational(first,rate),origin+Rational(first+hop,rate)};
        for(int ch=0;ch<channels;++ch) {
          double energy=0;for(auto n=first;n<first+hop;++n) {double v=samples[n*channels+ch];energy+=v*v;s.peak=std::max(s.peak,std::abs(v));}
          s.rms=std::max(s.rms,std::sqrt(energy/hop));
        }
        sound.push_back(s);
      }
      std::vector<double> levels;for(auto &s:sound) levels.push_back(s.rms);std::sort(levels.begin(),levels.end());
      double noise=levels.empty() ? 0:levels[levels.size()/5],threshold=std::min(quiet_max,std::max(0.0001,noise*quiet_ratio));
      for(std::size_t i=0;i<sound.size();++i) {
        auto &s=sound[i];acoustic.emplace_back(Json::Object{{"begin",s.begin.json()},{"end",s.end.json()},{"rms_max_channel",s.rms},{"peak",s.peak}});
        if(i && s.rms-sound[i-1].rms>=transient) event("transient",s.begin,s.begin,
          Json::Object{{"rms_rise",s.rms-sound[i-1].rms},{"peak",s.peak}},false);
      }
      for(std::size_t i=0;i<sound.size();) {
        if(sound[i].rms>threshold) {++i;continue;}
        auto first=i;while(i<sound.size() && sound[i].rms<=threshold) ++i;
        if(i-first>=std::size_t(persistence)) event("quiet",sound[first].begin,sound[i-1].end,
          Json::Object{{"threshold",threshold},{"noise_floor",noise},{"hops",std::int64_t(i-first)},
            {"meaning","acoustic gap; speech or word boundaries unknown"}},true);
      }
      if(sound.size()<std::size_t(persistence)) uncertainty.emplace_back("insufficient complete audio hops");
      audio_report=Json::Object{{"stream",audio},{"sample_rate",rate},{"hop_samples",hop},{"channel_mix","maximum channel RMS; no phase cancellation"},
        {"quiet_threshold",threshold},{"noise_floor",noise},{"points",acoustic},{"discarded_partial_samples",count%hop}};
    } else uncertainty.emplace_back("no decoded audio samples");
  } else uncertainty.emplace_back("no selected audio stream; overlapping music may mask speech gaps");
  if(!words.null()) {
    fields(words,"/words",{"format","version","source_digest","stream","cues"});
    if(words.at("format").dump()!=Json("freej-word-cues").dump() || words.at("version").dump()!="1") bad("/words","unsupported word cue format/version");
    if(words.at("source_digest").dump()!=Json(source.digest).dump()) bad("/words/source_digest","word cues refer to different source bytes");
    if(words.at("stream").dump()!=Json(audio).dump() || audio<0) bad("/words/stream","word cues require the selected audio stream");
    auto array=std::get_if<Json::Array>(&words.at("cues").value);if(!array || array->size()>10000) bad("/words/cues","expected at most 10000 imported cues");
    std::set<std::string> ids;
    for(auto &cue:*array) {
      fields(cue,"/words/cues",{"id","text","begin","end"});auto name=std::get_if<std::string>(&cue.at("id").value),text=std::get_if<std::string>(&cue.at("text").value);
      if(!name || name->empty() || !text || !ids.insert(*name).second) bad("/words/cues","expected unique stable IDs and text");
      auto a=time(cue.at("begin"),"/words/cues/begin"),b=time(cue.at("end"),"/words/cues/end");
      if(!(a<b) || a<source_begin || source_end<b) bad("/words/cues","cue outside indexed source range");
      cues.push_back(cue);event("protected_word",a,b,Json::Object{{"id",*name},{"text",*text},{"origin","user-imported; no transcription performed"}},false);
    }
  }
  // Bounded by fade direction and termination category, independent of source
  // length. Exact intervals and reasons remain on every individual event.
  for(auto &[reason,count]:incomplete_runs) uncertainty.emplace_back(reason+" ("+std::to_string(count)+" runs)");
  if(inspect(source.path).digest!=source.digest) throw Error("media_error","/assets","source changed during boundary indexing");
  Json::Object effective{{"black_luma",black},{"cut_change",cut},{"fade_step",fade},{"persistence",persistence},{"hop_ms",hop_ms},
    {"quiet_max",quiet_max},{"quiet_ratio",quiet_ratio},{"transient_rise",transient}};
  return Json::Object{{"ok",true},{"version",1},{"command","index-boundaries"},{"algorithm","freej-boundaries-2"},
    {"clip",id},{"source_digest",source.digest},{"source_path",source.path.string()},{"clock","source presentation time; half-open intervals"},
    {"begin",source_begin.json()},{"end",source_end.json()},{"settings",effective},{"video",video_report},{"audio",audio_report},
    {"word_cues",cues},{"events",events},{"uncertainty",uncertainty},
    {"mapping",map ? Json(Json::Object{{"source_begin",begin.json()},{"source_end",end.json()},{"sequence_at",at.json()},{"track_delay",delay.json()},
      {"formula","sequence_at + source_time - source_begin; intersect selected range"}}):Json()}};
}
Json boundary_command(const Project &p,const std::string &clip,const std::filesystem::path &settings,
                      const std::filesystem::path &words,bool map) {return boundary_index(p,clip,read(settings),words.empty() ? Json():read(words),map);}
}
