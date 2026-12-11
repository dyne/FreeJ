#include "mix.h"
#include "play_profile.h"
#include "play_progress.h"
#include "preview_index.h"
#include <algorithm>
#include <cmath>
#include <set>

namespace freej_edit {
namespace {
[[noreturn]] void bad(const std::string &f,const std::string &m) {throw Error("invalid_request",f,m);}
void fields(const Json &v,const std::string &f,std::initializer_list<const char *> keys) {
  auto o=std::get_if<Json::Object>(&v.value); if(!o) bad(f,"expected object");
  for(auto &[key,value]:*o) if(std::none_of(keys.begin(),keys.end(),[&](auto k){return key==k;})) bad(f+"/"+key,"unknown field");
}
double number(const Json &v,const std::string &f,double low,double high) {
  double n;
  if(auto x=std::get_if<double>(&v.value)) n=*x;
  else if(auto x=std::get_if<std::int64_t>(&v.value)) n=*x;
  else bad(f,"expected number");
  if(!std::isfinite(n) || n<low || high<n) bad(f,"number outside supported range"); return n;
}
std::string string(const Json &v,const std::string &f) {
  auto s=std::get_if<std::string>(&v.value); if(!s || s->empty() || s->find('\0')!=std::string::npos) bad(f,"expected nonempty string without NUL"); return *s;
}
Rational time(const Json &v,const std::string &f) {
  fields(v,f,{"num","den"});
  auto n=std::get_if<std::int64_t>(&v.at("num").value),d=std::get_if<std::int64_t>(&v.at("den").value);
  if(!n || !d || *n<0 || *d<1) bad(f,"expected nonnegative rational time"); return {*n,*d};
}
double real(Rational t) {return double(t.num)/t.den;}
const AudioTrack &track(const Project &p,const std::string &id) {
  auto i=std::find_if(p.audio_tracks.begin(),p.audio_tracks.end(),[&](auto &t){return t.id==id;});
  if(i==p.audio_tracks.end()) bad("/audio/tap","unknown audio track: "+id); return *i;
}
std::vector<std::string> dependencies(const Project &p,const std::string &name) {
  std::vector<std::string> out;
  if(name=="master") {
    std::set<std::string> replaced;
    for(auto &t:p.audio_tracks) if(!t.replace.empty()) replaced.insert(t.replace);
    for(auto &t:p.audio_tracks) if(!replaced.count(t.id)) out.push_back("post:"+t.id);
  } else if(name.starts_with("post:")) {
    auto &t=track(p,name.substr(5));out.push_back("pre:"+t.id);
    if(!t.sidechain.empty()) out.push_back(t.sidechain);
    if(!t.replace.empty()) out.push_back("post:"+t.replace);
  } else if(name.starts_with("pre:")) {
    auto &t=track(p,name.substr(4));
    for(auto &c:p.clips) if(c.kind=="audio" && c.track==t.id) out.push_back("source:"+c.id);
  } else if(name.starts_with("source:")) {
    auto id=name.substr(7);
    if(std::none_of(p.clips.begin(),p.clips.end(),[&](auto &c){return c.kind=="audio" && c.id==id;})) bad("/audio/tap","unknown audio source: "+id);
  } else bad("/audio/tap","expected source:CLIP, pre:TRACK, post:TRACK or master");
  return out;
}
}

// Identify only the inputs and routing that can reach this tap. Input order is
// significant for floating-point sums. The PCM fingerprint also checks the
// actual decoder and mixer output before a persisted beat index can be reused.
Json tap_dependencies(const Project &p,const std::string &name) {
  Json::Object nodes;
  std::function<void(const std::string &)> visit=[&](const std::string &tap) {
    if (nodes.contains(tap)) return;
    Json::Array inputs;
    for (const auto &dep:dependencies(p,tap)) {
      inputs.emplace_back(dep);
      visit(dep);
    }
    Json::Object node{{"inputs",std::move(inputs)}};
    if (tap=="master") node["gain"]=p.master_gain;
    else if (tap.starts_with("source:")) {
      const auto &clip=*std::find_if(p.clips.begin(),p.clips.end(),[&](const auto &c){return c.id==tap.substr(7);});
      node["source"]=clip.source.digest;
      node["stream"]=clip.stream;
      node["in"]=clip.begin.json(); node["out"]=clip.end.json();
      node["at"]=clip.at.json(); node["delay"]=track(p,clip.track).delay.json();
    } else if (tap.starts_with("pre:")) {
      const auto &t=track(p,tap.substr(4));
      node["limiter"]=t.limiter; node["input_gain"]=t.input_gain;
      Json::Array fades;
      for (const auto &clip:p.clips) if (clip.track==t.id)
        fades.emplace_back(Json::Array{clip.fade_in.json(),clip.fade_out.json()});
      node["fades"]=std::move(fades);
    } else {
      const auto &t=track(p,tap.substr(5));
      node["gain"]=t.gain; node["mute"]=t.mute; node["sidechain"]=t.sidechain;
      node["threshold"]=t.threshold; node["reduction"]=t.reduction;
      node["attack"]=t.attack.json(); node["release"]=t.release.json();
    }
    nodes.emplace(tap,std::move(node));
  };
  visit(name);
  return nodes;
}

void load_mix(Project &p) {
  const auto &audio=p.document.at("audio");
  if(audio.has("master_gain")) p.master_gain=number(audio.at("master_gain"),"/audio/master_gain",0,16);
  const auto &tracks=std::get<Json::Array>(p.document.at("tracks").value);
  for(std::size_t n=0;n<tracks.size();++n) {
    auto &v=tracks[n];auto f="/tracks/"+std::to_string(n)+"/mix";
    if(std::get<std::string>(v.at("kind").value)!="audio") {if(v.has("mix")) bad(f,"only audio tracks have mix controls");continue;}
    AudioTrack t;t.id=std::get<std::string>(v.at("id").value);
    if(v.has("mix")) {
      auto &m=v.at("mix");fields(m,f,{"gain","gain_db","limiter","mute","delay","replace","duck"});
      if(m.has("gain")) t.gain=number(m.at("gain"),f+"/gain",0,16);
      if(m.has("gain_db")) {
        if (m.has("gain")) bad(f+"/gain_db","choose one gain unit");
        t.gain_db=number(m.at("gain_db"),f+"/gain_db",-120,24);
        t.input_gain=std::pow(10.0,*t.gain_db/20.0);
      }
      if(m.has("limiter")) {
        auto enabled=std::get_if<bool>(&m.at("limiter").value);
        if (!enabled) bad(f+"/limiter","expected boolean");
        t.limiter=*enabled;
      }
      if(m.has("mute")) {auto b=std::get_if<bool>(&m.at("mute").value);if(!b) bad(f+"/mute","expected boolean");t.mute=*b;}
      if(m.has("delay")) t.delay=time(m.at("delay"),f+"/delay");
      if(m.has("replace")) t.replace=string(m.at("replace"),f+"/replace");
      if(m.has("duck")) {
        auto &d=m.at("duck");fields(d,f+"/duck",{"tap","threshold","reduction","attack","release"});
        t.sidechain=string(d.at("tap"),f+"/duck/tap");
        t.threshold=number(d.at("threshold"),f+"/duck/threshold",0,16);
        t.reduction=number(d.at("reduction"),f+"/duck/reduction",0,1);
        t.attack=time(d.at("attack"),f+"/duck/attack");t.release=time(d.at("release"),f+"/duck/release");
      }
    }
    p.audio_tracks.push_back(t);
  }
  // Replacement is a routing dependency even though the replaced pre tap stays available.
  std::map<std::string,int> state;
  std::function<void(const std::string &)> visit=[&](auto &name) {
    if(state[name]==1) bad("/tracks/mix","audio dependency feedback cycle");
    if(state[name]==2) return;state[name]=1;
    for(auto &dep:dependencies(p,name)) visit(dep);
    state[name]=2;
  };
  visit("master");
  for(auto &t:p.audio_tracks) {visit("post:"+t.id);if(!t.replace.empty()) (void)track(p,t.replace);}
  state.clear();
  std::function<void(const std::string &)> replacement=[&](auto &id) {
    if(state[id]==1) bad("/tracks/mix/replace","replacement feedback cycle");
    if(state[id]==2) return;state[id]=1;auto &t=track(p,id);
    if(!t.replace.empty()) replacement(t.replace);state[id]=2;
  };
  for(auto &t:p.audio_tracks) replacement(t.id);
  for(auto &c:p.clips) if(c.kind=="audio") p.finish=std::max(p.finish,c.at+track(p,c.track).delay+c.end-c.begin);
}

void AudioMix::source_pcm(const SequenceClip &c, std::int64_t first, std::int64_t end,
                          float *out, bool indexed, const std::function<void()> &checkpoint) {
  auto &t=track(p_,c.track);
  // One source-sample preroll permits interpolation across the trim edge.
  auto rate=int(std::get<std::int64_t>(c.source.streams[c.stream].at("sample_rate").value));
  const auto at=c.at+t.delay;
  AudioData data;
  auto preroll=Rational(1,rate);
  if (indexed) {
    auto source=c.begin-at;
    auto ready=c.preview_audio ? c.preview_audio->through(source+Rational(end,p_.sample_rate)+preroll) :
        std::unique_lock<std::timed_mutex>();
    const auto &index=c.preview_audio ? c.preview_audio->index() : c.audio_index;
    auto margin=Rational(1,index.minimum_sample_rate);
    auto &reader=readers_[c.id];
    if (!reader) reader=std::make_unique<AudioRangeReader>(c.source.input_path(),c.stream,index);
    data.blocks=reader->read(std::max(c.begin-preroll,source+Rational(first,p_.sample_rate)-margin),
                             std::min(c.end+preroll,source+Rational(end,p_.sample_rate)+margin),checkpoint);
  } else data=read_audio(c.source.input_path(),c.stream,c.begin-preroll,c.end+preroll);
  std::size_t b=0;
  for(auto i=first;i<end;++i) {
    if(checkpoint && i%4096==0) checkpoint();
    auto source=c.begin+Rational(i,p_.sample_rate)-at;
    while(b<data.blocks.size() && !(source<data.blocks[b].begin+Rational(data.blocks[b].count(),data.blocks[b].sample_rate))) ++b;
    if(b==data.blocks.size() || source<data.blocks[b].begin) continue;
    auto &block=data.blocks[b]; auto pos=(source-block.begin)*Rational(block.sample_rate);
    auto sample=pos.num/pos.den;
    // Preserve v2's accepted fractional-trim hold when no rate conversion is needed.
    auto fraction=block.sample_rate==p_.sample_rate ? 0.0:real(pos-Rational(sample));
    auto read=[&](int ch) {
      float a=block.samples[std::size_t(sample)*block.channels+ch],z=a;
      if(sample+1<block.count()) z=block.samples[std::size_t(sample+1)*block.channels+ch];
      else if(b+1<data.blocks.size() && data.blocks[b+1].begin==block.begin+Rational(block.count(),block.sample_rate)) z=data.blocks[b+1].samples[ch];
      return float(a+(z-a)*fraction);
    };
    for(int ch=0;ch<p_.audio_channels;++ch) {
      float value=0;
      if(block.channels==p_.audio_channels) value=read(ch);
      else if(block.channels==1) value=read(0);
      else if(p_.audio_channels==1) {for(int k=0;k<block.channels;++k) value+=read(k)/block.channels;}
      else if(ch<block.channels) value=read(ch);
      out[std::size_t(i-first)*p_.audio_channels+ch]=value;
    }
  }
}

const std::vector<float> &AudioMix::tap(const std::string &name,const std::function<void()> &checkpoint) {
  if(auto i=cache_.find(name);i!=cache_.end()) return i->second;
  auto deps=dependencies(p_,name);
  const bool window=end_>=0;
  const auto end_sample=window ? end_ : p_.sample_at(p_.finish);
  const auto frames=end_sample-first_;
  // Bound context-local decoded tap storage before allocation (including dependencies).
  constexpr std::size_t limit=256*1024*1024/sizeof(float);
  if(frames<0 || (p_.audio_channels && std::uint64_t(frames)>limit/p_.audio_channels))
    throw Error("unavailable_capability","/audio","offline tap cache exceeds 256 MiB");
  const auto count=std::size_t(frames)*p_.audio_channels;
  if(count>limit || allocated_>limit-count) throw Error("unavailable_capability","/audio","offline tap cache exceeds 256 MiB");
  allocated_+=count;
  if (auto *profile=PlayProfile::active)
    profile->mix_peak_bytes=std::max<std::uint64_t>(profile->mix_peak_bytes,allocated_*sizeof(float));
  struct Reservation {
    std::size_t &allocated;std::size_t count;bool keep=false;
    ~Reservation() {if(!keep) allocated-=count;}
  } reservation{allocated_,count};
  std::vector<float> out(std::size_t(count),0);
  if(name.starts_with("source:")) {
    auto &c=*std::find_if(p_.clips.begin(),p_.clips.end(),[&](auto &c){return c.id==name.substr(7);});
    auto &t=track(p_,c.track);
    const auto at=c.at+t.delay;
    const auto first=std::max(first_,ceiling(at*Rational(p_.sample_rate)));
    const auto end=std::min(end_sample,ceiling((at+c.end-c.begin)*Rational(p_.sample_rate)));
    if (first<end) source_pcm(c,first,end,out.data()+(first-first_)*p_.audio_channels,window,checkpoint);
    else readers_.erase(c.id);
  } else if(name.starts_with("pre:")) {
    for(auto &dep:deps) {
      auto &c=*std::find_if(p_.clips.begin(),p_.clips.end(),[&](auto &c){return "source:"+c.id==dep;});
      auto &t=track(p_,c.track);
      const auto at=c.at+t.delay, duration=c.end-c.begin;
      const auto clip_first=ceiling(at*Rational(p_.sample_rate));
      const auto clip_end=ceiling((at+duration)*Rational(p_.sample_rate));
      const auto first=std::max(first_,clip_first),end=std::min(end_sample,clip_end);
      if (first>=end) { limiters_.erase(c.id); readers_.erase(c.id); continue; }
      const auto offset=std::size_t(first-first_)*p_.audio_channels;
      std::vector<float> processed;
      const float *pcm;
      if (t.limiter) {
        const auto size=std::size_t(end-first)*p_.audio_channels;
        if (size>limit-allocated_)
          throw Error("unavailable_capability","/audio","dialogue buffer exceeds 256 MiB mix budget");
        if (auto *profile=PlayProfile::active)
          profile->mix_peak_bytes=std::max<std::uint64_t>(profile->mix_peak_bytes,(allocated_+size)*sizeof(float));
        processed.resize(size);
        auto read=[&](auto begin,auto stop,float *samples) { source_pcm(c,begin,stop,samples,true,checkpoint); };
        auto &limiter=limiters_[c.id];
        if (!limiter || limiter->output_position()!=first) {
          auto start=DialogueLimiter::seek_start(first,clip_first,p_.sample_rate,p_.audio_channels,t.input_gain,read);
          limiter=std::make_unique<DialogueLimiter>(p_.sample_rate,p_.audio_channels,start);
        }
        limiter->read(first,end,clip_end,t.input_gain,read,processed.data());
        if (end==clip_end) { limiters_.erase(c.id); readers_.erase(c.id); }
        pcm=processed.data();
      } else pcm=tap(dep,checkpoint).data()+offset;
      for(auto i=first;i<end;++i) {
        if(checkpoint && i%4096==0) checkpoint();
        auto elapsed=Rational(i,p_.sample_rate)-at,remain=duration-elapsed;
        double fade=1;
        if(Rational()<c.fade_in) fade=std::min(fade,real(elapsed*Rational(c.fade_in.den,c.fade_in.num)));
        if(Rational()<c.fade_out) fade=std::min(fade,real(remain*Rational(c.fade_out.den,c.fade_out.num)));
        auto sample=std::size_t(i-first)*p_.audio_channels;
        for(int ch=0;ch<p_.audio_channels;++ch) {
          float value=pcm[sample+ch];
          if (t.gain_db && !t.limiter) value=float(value*t.input_gain);
          out[offset+sample+ch]+=value*float(fade);
        }
      }
    }
  } else if(name.starts_with("post:")) {
    auto &t=track(p_,name.substr(5));auto &pre=tap("pre:"+t.id,checkpoint);
    const auto *side=t.sidechain.empty() ? nullptr:&tap(t.sidechain,checkpoint);
    const double attack=real(t.attack)*p_.sample_rate,release=real(t.release)*p_.sample_rate;
    double envelope=window && envelopes_.count(name) ? envelopes_.at(name) : 1;
    for(std::int64_t i=0;i<frames;++i) {
      if(checkpoint && i%4096==0) checkpoint();
      double peak=0;
      if(side) for(int ch=0;ch<p_.audio_channels;++ch) peak=std::max(peak,std::abs(double((*side)[std::size_t(i)*p_.audio_channels+ch])));
      double target=side && peak>t.threshold ? t.reduction:1;
      auto length=target<envelope ? attack:release;
      envelope=length<=0 ? target:envelope+(target-envelope)*std::min(1.0,1.0/length);
      for(int ch=0;ch<p_.audio_channels;++ch) {auto at=std::size_t(i)*p_.audio_channels+ch;out[at]=pre[at]*float(t.mute ? 0:t.gain*envelope);}
    }
    if (side && window) envelopes_[name]=envelope;
  } else {
    for(auto &dep:deps) {auto &pcm=tap(dep,checkpoint);for(std::size_t i=0;i<out.size();++i) {
      if(checkpoint && i%8192==0) checkpoint();out[i]+=pcm[i];}}
    for(auto &v:out) v*=float(p_.master_gain);
  }
  auto &result=cache_.emplace(name,std::move(out)).first->second;
  reservation.keep=true;
  return result;
}

AudioWindow::AudioWindow(const Project &p):block_(p),stateful_(std::any_of(p.audio_tracks.begin(),p.audio_tracks.end(),
    [](const AudioTrack &track){return !track.sidechain.empty();})) {}

std::vector<float> AudioWindow::read(const std::string &name,std::int64_t first,std::int64_t end,
                                     const std::function<void()> &checkpoint) {
  const auto &p=block_.p_;
  PlayProgress::Phase progress("preparing device/source audio window "+name);
  progress.work("mixed samples",std::nullopt);
  std::uint64_t mixed=0;
  const auto total=p.sample_at(p.finish);
  if (first<0 || end<first || total<end) bad("/audio","requested PCM outside sequence");
  std::vector<float> output;
  if (std::uint64_t(end-first)>output.max_size()/std::max(p.audio_channels,1))
    throw Error("unavailable_capability","/audio","PCM span exceeds addressable storage");
  output.reserve(std::size_t(end-first)*p.audio_channels);
  while (first<end) {
    const auto target=first-first%block_size;
    if (block_.end_<0 || name!=tap_ || target<block_.first_) {
      block_.envelopes_.clear();
      block_.limiters_.clear();
      block_.readers_.clear();
      block_.end_=stateful_ ? 0 : target;
      block_.first_=-1;
      tap_=name;
    }
    while (block_.first_!=target) {
      auto begin=stateful_ ? block_.end_ : target;
      block_.first_=begin;
      block_.end_=begin+std::min(block_size,total-begin);
      block_.cache_.clear();
      block_.allocated_=0;
      try {
        block_.tap(name,checkpoint);
        mixed+=block_.end_-block_.first_; progress.update(mixed);
      } catch (...) {
        block_.end_=-1; // Interrupted partial envelopes cannot seed a retry.
        throw;
      }
    }
    const auto &pcm=block_.cache_.at(name);
    const auto stop=std::min(end,block_.end_);
    output.insert(output.end(),pcm.begin()+std::size_t(first-target)*p.audio_channels,
                  pcm.begin()+std::size_t(stop-target)*p.audio_channels);
    first=stop;
  }
  return output;
}

Json mix_report(const Project &p) {
  Json::Array taps; Json::Object dialogue;
  for(auto &c:p.clips) if(c.kind=="audio") taps.emplace_back("source:"+c.id);
  for(auto &t:p.audio_tracks) if (t.gain_db || t.limiter)
    dialogue[t.id]=Json::Object{{"gain_db",t.gain_db.value_or(0)},{"amplitude",t.input_gain},{"limiter",t.limiter},
        {"sample_peak_ceiling",t.limiter ? Json(.79) : Json()},{"compensated_lookahead_samples",t.limiter ? p.sample_rate*5/1000-1 : 0}};
  for(auto &t:p.audio_tracks) {taps.emplace_back("pre:"+t.id);taps.emplace_back("post:"+t.id);}
  taps.emplace_back("master");
  return Json::Object{{"taps",taps},{"dialogue",std::move(dialogue)},{"master_gain",p.master_gain},{"resampling","linear for differing rates; equal-rate interval hold; zero algorithmic latency; source timestamps preserved"},
    {"channels","identity; mono duplicate; multichannel to mono arithmetic mean; otherwise indexed channels with zero padding"},
    {"headroom","float sum; optional per-clip dialogue limiting before fades; explicit master_gain"},{"delay","nonnegative intentional track delay; no hidden processing delay"}};
}
Json audio_tap(const Project &p,const std::string &name,std::int64_t frame) {
  if(!p.sequence) throw Error("unavailable_capability","/audio","named taps require a version 2 sequence");
  auto r=p.request(frame);AudioWindow mix(p);auto pcm=mix.read(name,r.first_sample,r.end_sample);Json::Array channels;
  for(int ch=0;ch<p.audio_channels;++ch) {
    double sum=0,peak=0;for(auto i=r.first_sample;i<r.end_sample;++i) {auto v=pcm[std::size_t(i-r.first_sample)*p.audio_channels+ch];sum+=double(v)*v;peak=std::max(peak,std::abs(double(v)));}
    channels.emplace_back(Json::Object{{"rms",r.first_sample==r.end_sample ? 0.0:std::sqrt(sum/(r.end_sample-r.first_sample))},{"peak",peak}});
  }
  auto count=std::size_t(r.end_sample-r.first_sample)*p.audio_channels;
  return Json::Object{{"ok",true},{"tap",name},{"frame",frame},{"first_sample",r.first_sample},{"end_sample",r.end_sample},{"channels",channels},
    {"pcm_f32le_sha256",digest_pcm(count ? pcm.data():nullptr,count)},{"mix",mix_report(p)}};
}
}
