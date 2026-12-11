#include "analysis.h"
#include "beat_control.h"
#include <config.h>
#ifdef WITH_AUDIO
#include "file_beats.h"
#include <audio_collector.h>
#include <beat_processor.h>
#include <samplerate.h>
#endif
#include <algorithm>
#include <cmath>
#include <fstream>
#include <numbers>
#include <set>
#include <fcntl.h>
#include <cerrno>
#include <unistd.h>
extern "C" {
#include <libavcodec/avcodec.h>
}

namespace freej_edit {
namespace {
constexpr const char *algorithm="freej-file-features-1/mix-1";
[[noreturn]] void bad(const std::string &f,const std::string &m) {throw Error("invalid_request",f,m);}
void fields(const Json &v,const std::string &f,std::initializer_list<const char *> keys) {
  auto o=std::get_if<Json::Object>(&v.value);if(!o) bad(f,"expected object");
  for(auto &[key,value]:*o) if(std::none_of(keys.begin(),keys.end(),[&](auto k){return key==k;})) bad(f+"/"+key,"unknown field");
}
double num(const Json &v,const std::string &f,double low,double high) {
  double n;
  if(auto x=std::get_if<double>(&v.value)) n=*x;
  else if(auto x=std::get_if<std::int64_t>(&v.value)) n=*x;
  else bad(f,"expected number");
  if(!std::isfinite(n) || n<low || high<n) bad(f,"number outside permitted domain");return n;
}
int integer(const Json &v,const std::string &f,int low,int high) {
  auto n=std::get_if<std::int64_t>(&v.value);if(!n || *n<low || *n>high) bad(f,"integer outside permitted domain");return *n;
}
std::string str(const Json &v,const std::string &f) {
  auto s=std::get_if<std::string>(&v.value);if(!s || s->empty() || s->find('\0')!=std::string::npos) bad(f,"expected nonempty string without NUL");return *s;
}
Rational time(const Json &v,const std::string &f) {
  fields(v,f,{"num","den"});auto n=std::get_if<std::int64_t>(&v.at("num").value),d=std::get_if<std::int64_t>(&v.at("den").value);
  if(!n || !d || *n<0 || *d<1) bad(f,"expected nonnegative rational time");return {*n,*d};
}
double real(Rational t) {return double(t.num)/t.den;}
std::string hash(const std::string &s) {return digest_bytes(reinterpret_cast<const std::uint8_t *>(s.data()),s.size());}
Json read_json(const std::filesystem::path &path,std::size_t limit) {
  std::ifstream in(path,std::ios::binary);if(!in) bad("/settings","could not open JSON file");
  std::string data;char c;while(in.get(c)) {if(data.size()>=limit) bad("/settings","JSON file exceeds limit");data+=c;}
  if(!in.eof()) bad("/settings","could not read JSON file");return Json::parse(data);
}
Json settings(const Json &v,int rate) {
  fields(v,"/analysis",{"window","hop","channel_mix","bands","onset_threshold"});
  int window=v.has("window") ? integer(v.at("window"),"/analysis/window",64,8192):1024;
  if(window&(window-1)) bad("/analysis/window","expected power of two");
  int hop=v.has("hop") ? integer(v.at("hop"),"/analysis/hop",1,window):window/4;
  std::string channel=v.has("channel_mix") ? str(v.at("channel_mix"),"/analysis/channel_mix"):"mean";
  if(channel!="mean" && channel!="left" && channel!="right") bad("/analysis/channel_mix","expected mean, left or right");
  Json::Array bands;
  if(v.has("bands")) {
    auto a=std::get_if<Json::Array>(&v.at("bands").value);if(!a || a->size()>32) bad("/analysis/bands","expected at most 32 Hz bands");bands=*a;
  } else bands={Json::Object{{"name","bass"},{"low_hz",20},{"high_hz",250}},
               Json::Object{{"name","mid"},{"low_hz",250},{"high_hz",2000}},
               Json::Object{{"name","high"},{"low_hz",2000},{"high_hz",rate/2}}};
  std::set<std::string> names;
  for(auto &b:bands) {
    fields(b,"/analysis/bands",{"name","low_hz","high_hz"});auto name=str(b.at("name"),"/analysis/bands/name");
    if(!names.insert(name).second) bad("/analysis/bands/name","duplicate band name");
    auto low=num(b.at("low_hz"),"/analysis/bands/low_hz",0,rate/2),high=num(b.at("high_hz"),"/analysis/bands/high_hz",0,rate/2);
    if(!(low<high)) bad("/analysis/bands","expected increasing Hz bounds within Nyquist");
  }
  return Json::Object{{"window",window},{"hop",hop},{"channel_mix",channel},{"bands",bands},
    {"onset_threshold",v.has("onset_threshold") ? num(v.at("onset_threshold"),"/analysis/onset_threshold",0.000001,16):0.02}};
}
double feature(const Json &point,const std::string &name) {
  if(name=="rms" || name=="peak" || name=="onset_strength") return num(point.at(name),"/audio_reactions/feature",0,1e9);
  if(name.starts_with("band:")) return num(point.at("bands").at(name.substr(5)),"/audio_reactions/feature",0,1e9);
  bad("/audio_reactions/feature","expected rms, peak, onset_strength or band:NAME");
}
void write_cache(const Project &p,const std::filesystem::path &directory,const std::string &key,const Json &value) {
  std::error_code ec;
  std::filesystem::create_directories(directory,ec);if(ec) throw Error("output_error","/cache","cannot create analysis cache directory");
  const auto file=directory/(key+".json");
  auto absolute=std::filesystem::weakly_canonical(file);
  if(absolute==p.project_path) bad("/cache","cache cannot replace project");
  for(auto &c:p.clips) if(absolute==c.source.path) bad("/cache","cache cannot replace source");
  for(auto &layout:p.layouts) for(auto &t:layout.titles)
    if(absolute==std::filesystem::weakly_canonical(t.font)) bad("/cache","cache cannot replace font");
  // O_EXCL and link publish complete bytes without replacing existing paths or following symlinks.
  auto pattern=(directory/(".analysis-XXXXXX")).string();std::vector<char> name(pattern.begin(),pattern.end());name.push_back(0);
  int fd=mkstemp(name.data());if(fd<0) throw Error("output_error","/cache","cannot create cache temporary file");
  struct Temp {int fd;std::string name;~Temp(){if(fd>=0) ::close(fd);::unlink(name.c_str());}} temp{fd,name.data()};
  const auto bytes=value.dump();std::size_t offset=0;
  while(offset<bytes.size()) {auto n=::write(fd,bytes.data()+offset,bytes.size()-offset);if(n<=0) throw Error("output_error","/cache","cannot write complete cache");offset+=n;}
  if(::fsync(fd)<0) throw Error("output_error","/cache","cannot flush cache");
  if(::link(temp.name.c_str(),file.c_str())<0 && errno!=EEXIST) throw Error("output_error","/cache","cannot publish cache");
}
}

std::size_t RecordedBeatIndex::after(Rational t) const {
  auto next=std::upper_bound(events.begin(),events.end(),t,[&](Rational value,const RecordedBeat &beat) {
    return value<Rational(beat.sample,rate);
  });
  return std::size_t(next-events.begin());
}

#ifdef WITH_AUDIO
namespace {
constexpr std::size_t max_events=8192;
void append_beat(RecordedBeatIndex &index,const BeatProcessor::Beat &event) {
  if (index.events.size()>=max_events)
    throw Error("unavailable_capability","/analysis","beat index exceeds 8192 events");
  index.events.push_back({std::int64_t(event.frame),event.bpm});
}
void downmix(std::vector<float> &pcm,int channels) {
  if (channels==1) return;
  const auto frames=pcm.size()/channels;
  for (std::size_t i=0;i<frames;++i) {
    double sum=0;
    for (int ch=0;ch<channels;++ch) sum+=pcm[i*channels+ch];
    pcm[i]=float(sum/channels);
  }
  pcm.resize(frames);
}
}

RecordedFileBeats index_file_beats(const std::filesystem::path &path,int stream,BeatProcessor::Tempo tempo) {
  RecordedFileBeats index;
  AudioStreamReader reader(path,stream);
  AudioBlock block;
  std::optional<BeatProcessor> processor;
  BeatObservation latest;
  std::string pcm_key;
  const std::array<float,4096> silence{};
  const auto beat=[&](const BeatProcessor::Beat &event){ append_beat(index.beats,event); };
  while (reader.next(block)) {
    if (!processor) {
      index.origin=block.begin;
      index.beats.rate=block.sample_rate;
      processor.emplace(block.sample_rate);
      processor->applyTempo(tempo);
      processor->observe([&](const BeatProcessor::Tick &tick){
        latest.update(tick);
        index.points.push_back(latest);
      });
    }
    if (block.sample_rate!=index.beats.rate)
      bad("/audio_stream","file beat source requires a continuous sample rate");
    const auto first=(block.begin-index.origin)*Rational(index.beats.rate);
    if (first.den!=1 || first.num<index.frames) bad("/audio_stream","invalid file sample clock");
    if (first.num>std::int64_t(1800)*index.beats.rate-block.count())
      throw Error("unavailable_capability","/analysis","beat index exceeds 30 minutes");
    // Gaps in the source timeline carry silence on the original sample grid.
    while (index.frames<first.num) {
      const auto count=std::min<std::int64_t>(silence.size(),first.num-index.frames);
      processor->process(std::span(silence).first(count),beat);
      index.frames+=count;
    }
    downmix(block.samples,block.channels);
    pcm_key=hash(pcm_key+std::to_string(first.num)+":"+digest_pcm(block.samples.data(),block.samples.size()));
    processor->process(block.samples,beat);
    index.frames+=block.samples.size();
  }
  if (!processor) bad("/audio_stream","file beat source has no decoded samples");
  processor->finishObservations();
  Json identity=Json::Object{{"detector",recorded_beat_detector},{"script_features",1},{"origin",index.origin.json()},
    {"stream",stream},{"rate",index.beats.rate},{"frames",index.frames},{"pcm",pcm_key},{"channel_mix","mean"},
    {"decoder",std::int64_t(avcodec_version())},{"fftw",fftw_version},{"resampler",src_get_version()},
    {"tempo_mode",int(tempo.mode)},{"tempo_bpm",tempo.mode==BeatProcessor::TempoMode::Free ? 0.0:BeatProcessor::foldTempo(tempo.bpm)}};
  index.beats.cache=Json::Object{{"key",hash(identity.dump())}};
  return index;
}
#endif

RecordedBeatIndex index_recorded_beats(const Project &p,const std::string &tap,const std::filesystem::path &directory) {
#ifndef WITH_AUDIO
  throw Error("unavailable_capability","/analysis","build has no beat analysis backend");
#else
  if (!p.sequence || !p.audio_channels)
    throw Error("unavailable_capability","/analysis","beat analysis requires version-2 file PCM audio");
  if (Rational(1800)<p.finish)
    throw Error("unavailable_capability","/analysis","beat index exceeds 30 minutes");
  const auto frames=p.sample_at(p.finish);
  Json dependencies=Json::Object{{"detector",recorded_beat_detector},{"mix_version",1},{"channel_mix","mean"},
    {"sample_rate",p.sample_rate},{"channels",p.audio_channels},{"frames",frames},{"tap",tap},
    {"graph",tap_dependencies(p,tap)},{"decoder",std::int64_t(avcodec_version())},
    {"fftw",fftw_version},{"resampler",src_get_version()}};
  const auto graph_key=hash(dependencies.dump());
  const auto file=directory/(graph_key+".json");
  RecordedBeatIndex index{p.sample_rate,{},{}};
  std::optional<std::string> cached_key;
  if (!directory.empty() && std::filesystem::is_regular_file(std::filesystem::symlink_status(file))) {
    try {
      const auto stored=read_json(file,1024*1024);
      const auto &rows=std::get<Json::Array>(stored.at("events").value);
      const auto key=str(stored.at("key"),"/cache");
      if (rows.size()<=max_events && str(stored.at("sha256"),"/cache")==hash(key+stored.at("events").dump())) {
        std::int64_t previous=-1;
        for (const auto &row:rows) {
          const auto &pair=std::get<Json::Array>(row.value);
          if (pair.size()!=2) bad("/cache","invalid beat row");
          const auto sample=std::get<std::int64_t>(pair[0].value);
          if (sample<=previous || sample>=frames) bad("/cache","invalid beat order or time");
          index.events.push_back({sample,num(pair[1],"/cache",1,1000)});
          previous=sample;
        }
        cached_key=key;
      }
    } catch (const std::exception &) { index.events.clear(); }
  }

  auto scan=[&](bool detect) {
    // Chain fixed-size block digests. Both the fingerprint and the processor
    // see exactly the same mono frames, including silence before placement.
    std::string fingerprint=graph_key;
    AudioWindow mix(p);
    std::optional<BeatProcessor> processor;
    if (detect) processor.emplace(p.sample_rate);
    for (std::int64_t first=0;first<frames;) {
      const auto end=std::min(first+32768,frames);
      auto pcm=mix.read(tap,first,end);
      downmix(pcm,p.audio_channels);
      fingerprint=hash(fingerprint+digest_pcm(pcm.data(),pcm.size()));
      if (processor) processor->process(pcm,[&](const BeatProcessor::Beat &event) {
        append_beat(index,event);
      });
      first=end;
    }
    return fingerprint;
  };

  auto key=scan(!cached_key);
  const bool hit=cached_key && *cached_key==key;
  if (cached_key && !hit) {
    index.events.clear();
    key=scan(true);
  }
  if (!directory.empty() && !hit) {
    Json::Array rows;
    for (const auto &event:index.events) rows.emplace_back(Json::Array{event.sample,event.bpm});
    Json events(std::move(rows));
    const auto checksum=hash(key+events.dump());
    write_cache(p,directory,graph_key,Json::Object{{"key",key},{"sha256",checksum},{"events",std::move(events)}});
  }
  index.cache=Json::Object{{"key",key},{"hit",hit},{"path",directory.empty() ? Json():Json(file.string())}};
  return index;
#endif
}

Json analyze(const Project &p,const std::string &tap,const Json &requested,const std::filesystem::path &directory) {
#ifndef WITH_AUDIO
  throw Error("unavailable_capability","/analysis","build has no FFT backend");
#else
  if(!p.sequence || !p.audio_channels) throw Error("unavailable_capability","/analysis","analysis requires version-2 file PCM audio");
  const auto config=settings(requested,p.sample_rate);
  const int window=integer(config.at("window"),"/analysis/window",64,8192),hop=integer(config.at("hop"),"/analysis/hop",1,8192);
  const auto frames=p.sample_at(p.finish);const auto points=ceiling(Rational(frames,hop))+1;
  if(points>32768 || points*(window/2+40)>2000000) throw Error("unavailable_capability","/analysis","analysis exceeds 32768 points or two million spectral values; increase hop or shorten project");
  AudioMix mix(p);const auto &pcm=mix.tap(tap);
  Json::Array identities;
  for(auto &c:p.clips) identities.emplace_back(Json::Object{{"asset",c.asset},{"sha256",c.source.digest}});
#ifndef __FFTWFLOAT__
  const char *backend=fftw_version;
#else
  const char *backend=fftwf_version;
#endif
  Json dependencies=Json::Object{{"algorithm",algorithm},{"fft_backend",backend},{"decoder_version",std::int64_t(avcodec_version())},
    {"assets",identities},{"project",p.document},{"tap",tap},{"settings",config},
    {"tap_pcm_sha256",digest_pcm(pcm.data(),pcm.size())}};
  const auto key=hash(dependencies.dump());const auto cache_file=directory/(key+".json");
  if(!directory.empty() && std::filesystem::is_regular_file(std::filesystem::symlink_status(cache_file))) {
    try {
      auto envelope=read_json(cache_file,64*1024*1024);auto result=envelope.at("result");
      if(str(envelope.at("key"),"/cache")==key && str(envelope.at("sha256"),"/cache")==hash(result.dump()) &&
         str(result.at("algorithm"),"/cache")==algorithm && std::get<Json::Array>(result.at("points").value).size()==std::size_t(points)) {
        std::get<Json::Object>(result.value)["cache"]=Json::Object{{"key",key},{"hit",true},{"path",cache_file.string()}};return result;
      }
    } catch(const std::exception &) { /* Invalid/partial cache is a miss; existing bytes are preserved. */ }
  }
  const auto channel=str(config.at("channel_mix"),"/analysis/channel_mix");
  if(channel=="right" && p.audio_channels<2) bad("/analysis/channel_mix","right channel is absent");
  auto sample=[&](std::int64_t i) {
    if(i<0 || i>=frames) return 0.0;
    if(channel=="left" || channel=="right") return double(pcm[std::size_t(i)*p.audio_channels+(channel=="right")]);
    double sum=0;for(int ch=0;ch<p.audio_channels;++ch) sum+=pcm[std::size_t(i)*p.audio_channels+ch];return sum/p.audio_channels;
  };
  FFT fft(window);std::vector<float> work(window),magnitude(fft.bins());std::vector<double> hann(window);
  double normalization=0;
  for(int n=0;n<window;++n) {hann[n]=0.5-0.5*std::cos(2*std::numbers::pi*n/window);normalization+=hann[n];}
  Json::Array rows,onsets;double previous_peak=0;std::int64_t last_onset=-p.sample_rate;double total_peak=0;
  const auto threshold=num(config.at("onset_threshold"),"/analysis/onset_threshold",0,16);
  for(std::int64_t index=0;index<points;++index) {
    const auto center=index*hop;
    double sum=0,peak=0;
    for(int n=0;n<window;++n) {auto v=sample(center-window/2+n);sum+=v*v;peak=std::max(peak,std::abs(v));work[n]=v*hann[n];}
    fft.Impulse2Magnitude(work.data(),magnitude.data());Json::Array spectrum;
    for(int k=0;k<fft.bins();++k) {magnitude[k]*=(k==0 || k==window/2 ? 1:2)/normalization;spectrum.emplace_back(double(magnitude[k]));}
    Json::Object bands;
    for(auto &b:std::get<Json::Array>(config.at("bands").value)) {
      double energy=0,low=num(b.at("low_hz"),"/analysis",0,p.sample_rate/2),high=num(b.at("high_hz"),"/analysis",0,p.sample_rate/2);
      for(int k=0;k<fft.bins();++k) {double hz=double(k)*p.sample_rate/window;if(low<=hz && hz<high) energy+=double(magnitude[k])*magnitude[k];}
      bands[str(b.at("name"),"/analysis")]=std::sqrt(energy);
    }
    double hop_peak=0;for(auto i=std::max<std::int64_t>(0,center-hop);i<center;++i) hop_peak=std::max(hop_peak,std::abs(sample(i)));
    auto strength=std::max(0.0,hop_peak-previous_peak);previous_peak=hop_peak;total_peak=std::max(total_peak,peak);
    if(strength>threshold && center-last_onset>=p.sample_rate/10) {
      onsets.emplace_back(Json::Object{{"sample",center},{"time",Rational(center,p.sample_rate).json()},{"strength",strength},
        {"confidence",strength/(strength+threshold)}});last_onset=center;
    }
    rows.emplace_back(Json::Object{{"sample",center},{"time",Rational(center,p.sample_rate).json()},{"rms",std::sqrt(sum/window)},
      {"peak",peak},{"spectrum",spectrum},{"bands",bands},{"onset_strength",strength}});
  }
  Json bpm;double confidence=0;std::string reason="fewer than four onsets";Json::Array beats;
  if(total_peak<1e-5) reason="silence";
  else if(onsets.size()>=4) {
    std::vector<double> intervals;for(std::size_t i=1;i<onsets.size();++i) intervals.push_back(real(time(onsets[i].at("time"),"/onsets")-time(onsets[i-1].at("time"),"/onsets")));
    auto sorted=intervals;std::sort(sorted.begin(),sorted.end());double median=sorted[sorted.size()/2];
    double regular=std::count_if(intervals.begin(),intervals.end(),[&](auto v){return std::abs(v-median)<=median*0.15;})/double(intervals.size());
    auto tempo=60/median;confidence=regular;
    for(auto &o:onsets) confidence=std::min(confidence,num(o.at("confidence"),"/onsets",0,1));
    if(tempo<60 || tempo>180) reason="tempo outside 60..180 BPM";
    else if(regular<0.8 || confidence<0.5) reason="onset intervals lack confident regularity";
    else {bpm=tempo;reason="regular onset envelope intervals";for(auto &o:onsets) beats.emplace_back(Json::Object{{"sample",o.at("sample")},{"time",o.at("time")},{"confidence",confidence}});}
  }
  Json result=Json::Object{{"ok",true},{"algorithm",algorithm},{"fft_backend",backend},{"sample_rate",p.sample_rate},{"channels",p.audio_channels},{"tap",tap},{"settings",config},
    {"alignment","centered periodic Hann FFT; unwindowed centered RMS/peak; zero padding; time is window center; onsets timestamp trailing-hop end"},
    {"spectrum","single-sided complex magnitude / Hann sum; interior bins doubled; band value sqrt(sum(magnitude^2)); half-open Hz bands"},
    {"points",rows},{"onsets",onsets},{"beat",Json::Object{{"bpm",bpm},{"confidence",confidence},{"abstained",bpm.null()},{"reason",reason},
      {"tempo_min",60},{"tempo_max",180},{"events",beats}}}};
  if(!directory.empty()) write_cache(p,directory,key,Json::Object{{"key",key},{"sha256",hash(result.dump())},{"result",result}});
  std::get<Json::Object>(result.value)["cache"]=Json::Object{{"key",key},{"hit",false},{"path",directory.empty() ? Json():Json(cache_file.string())}};
  return result;
#endif
}

void load_reactions(Project &p,ProjectLoadMode mode) {
  if(!p.document.has("audio_reactions")) return;
  auto list=std::get_if<Json::Array>(&p.document.at("audio_reactions").value);if(!list || list->size()>64) bad("/audio_reactions","expected at most 64 mappings");
  std::map<std::string,RecordedBeatIndex> beat_indexes;
  std::set<std::string> ids,targets;
  for(auto &c:p.clips) ids.insert(c.id);for(auto &t:p.layout().titles) ids.insert(t.id);for(auto &e:p.effects) ids.insert(e.id);
  for(auto key:{"assets","tracks"}) for(auto &v:std::get<Json::Array>(p.document.at(key).value)) ids.insert(str(v.at("id"),"/id"));
  ids.insert(str(p.document.at("id"),"/id"));
  for(auto &v:*list) {
    fields(v,"/audio_reactions",{"id","target","tap","feature","analysis","gain","bias","min","max","attack","release","pulse_duration"});
    const auto id=str(v.at("id"),"/audio_reactions/id");if(!ids.insert(id).second) bad("/audio_reactions/id","IDs must be globally unique");
    const auto &target=v.at("target");fields(target,"/audio_reactions/target",{"kind","id","parameter"});
    const auto kind=str(target.at("kind"),"/audio_reactions/target/kind"),entity=str(target.at("id"),"/audio_reactions/target/id"),parameter=str(target.at("parameter"),"/audio_reactions/target/parameter");
    if(!targets.insert(kind+":"+entity+":"+parameter).second) bad("/audio_reactions/target","duplicate control target");
    std::vector<Automation *> destinations;double low=0,high=1;
    if(kind=="clip") {
      auto c=std::find_if(p.clips.begin(),p.clips.end(),[&](auto &c){return c.id==entity && c.kind=="video";});
      if(c==p.clips.end() || (parameter!="scale" && parameter!="opacity" && parameter!="x" && parameter!="y")) bad("/audio_reactions/target","unknown numeric video clip control");
      if(c->controls.count(parameter)) bad("/audio_reactions/target","target already has explicit automation");
      low=parameter=="scale" ? 0.0625:parameter=="opacity" ? 0:-32768;high=parameter=="scale" ? 16:parameter=="opacity" ? 1:32768;
      destinations.push_back(&c->controls[parameter]);
    } else if(kind=="title") {
      const auto &titles=p.layout().titles;
      const auto t=std::find_if(titles.begin(),titles.end(),[&](const auto &t){return t.id==entity;});
      if(t==titles.end() || parameter!="scale") bad("/audio_reactions/target","only title scale is permitted");
      const auto index=t-titles.begin();
      // Each layout typesets the same title list in document order.
      for (auto &layout:p.layouts) destinations.push_back(&layout.titles[index].controls[parameter]);
      low=0.0625;high=16;
    } else if(kind=="effect") {
      auto e=std::find_if(p.effects.begin(),p.effects.end(),[&](auto &e){return e.id==entity;});
      if(e==p.effects.end()) bad("/audio_reactions/target","unknown effect");
      auto &params=std::get<Json::Array>(e->descriptor.at("parameters").value);
      auto d=std::find_if(params.begin(),params.end(),[&](auto &d){return str(d.at("id"),"/effect")==parameter;});
      if(d==params.end() || str(d->at("type"),"/effect")!="number") bad("/audio_reactions/target","only numeric installed effect parameters are permitted");
      if(e->parameters.count(parameter)) bad("/audio_reactions/target","target already has explicit automation");
      destinations.push_back(&e->parameters[parameter]);
    } else bad("/audio_reactions/target/kind","expected clip, title or effect");
    double minimum=num(v.at("min"),"/audio_reactions/min",low,high),maximum=num(v.at("max"),"/audio_reactions/max",minimum,high),
      gain=num(v.at("gain"),"/audio_reactions/gain",-1e6,1e6),bias=num(v.at("bias"),"/audio_reactions/bias",low,high);
    const auto attack_seconds=real(time(v.at("attack"),"/audio_reactions/attack"));
    const auto release_seconds=real(time(v.at("release"),"/audio_reactions/release"));
    std::filesystem::path cache;
    if(p.document.has("analysis_cache")) {
      const auto relative=std::filesystem::path(str(p.document.at("analysis_cache"),"/analysis_cache"));
      if (relative.is_absolute()) bad("/analysis_cache","expected project-relative cache directory");
      if (mode==ProjectLoadMode::regular) cache=p.project_path.parent_path()/relative;
    }
    auto tap=str(v.at("tap"),"/audio_reactions/tap"),name=str(v.at("feature"),"/audio_reactions/feature");
    if (name=="beat_pulse" || name=="beat_phase" || name=="beat_bpm") {
      const auto &settings=v.at("analysis");
      fields(settings,"/audio_reactions/analysis",{"detector"});
      if (!settings.has("detector") || str(settings.at("detector"),"/audio_reactions/analysis/detector")!=recorded_beat_detector)
        bad("/audio_reactions/analysis/detector","beat features require btrack-v1");
      const auto feature=name=="beat_pulse" ? BeatFeature::pulse:
          name=="beat_phase" ? BeatFeature::phase:BeatFeature::bpm;
      Rational pulse(1,10);
      if (v.has("pulse_duration")) {
        if (feature!=BeatFeature::pulse) bad("/audio_reactions/pulse_duration","only beat_pulse accepts a duration");
        pulse=time(v.at("pulse_duration"),"/audio_reactions/pulse_duration");
        if (pulse<Rational(1,1000) || Rational(1)<pulse) bad("/audio_reactions/pulse_duration","expected 0.001 to 1 second");
      }
      auto found=beat_indexes.find(tap);
      if (found==beat_indexes.end()) found=beat_indexes.emplace(tap,index_recorded_beats(p,tap,cache)).first;
      const auto &index=found->second;
      auto control=std::make_shared<BeatControl>(index,feature,pulse,p.finish,
          BeatMapping{gain,bias,minimum,maximum,attack_seconds,release_seconds});
      for (auto *destination:destinations) destination->beat=control;
      p.beat_reactions.emplace(id,std::move(control));
      p.reactions.emplace_back(Json::Object{{"id",id},{"target",target},{"tap",tap},{"feature",name},
        {"analysis_key",index.cache.at("key")},{"event_count",std::int64_t(index.events.size())},{"mapping",v}});
      continue;
    }
    if (v.has("pulse_duration")) bad("/audio_reactions/pulse_duration","only beat_pulse accepts a duration");
    if (p.output_count()>65536) throw Error("unavailable_capability","/audio_reactions","control curve exceeds 65536 frames");
    const auto attack=attack_seconds*p.sample_rate,release=release_seconds*p.sample_rate;
    auto analysis=analyze(p,tap,v.at("analysis"),cache);auto &points=std::get<Json::Array>(analysis.at("points").value);
    if(points.empty()) bad("/audio_reactions","tap has no analysis points");
    const auto hop=integer(analysis.at("settings").at("hop"),"/analysis/hop",1,8192);
    double envelope=std::clamp(bias,minimum,maximum);
    Automation control{envelope,"hold",{}};
    Json::Array curve;std::int64_t sample=0;
    for(std::int64_t frame=0;frame<p.output_count();++frame) {
      auto request=p.request(frame);double raw=0;
      while(sample<=request.first_sample) {
        raw=feature(points[std::min<std::size_t>(sample/hop,points.size()-1)],name);
        auto desired=std::clamp(bias+gain*raw,minimum,maximum),length=desired<envelope ? release:attack;
        envelope=length<=0 ? desired:envelope+(desired-envelope)*std::min(1.0,1.0/length);++sample;
      }
      raw=feature(points[std::min<std::size_t>(request.first_sample/hop,points.size()-1)],name);
      control.keys.push_back({request.begin,envelope});
      curve.emplace_back(Json::Object{{"frame",frame},{"time",request.begin.json()},{"raw",raw},{"value",envelope}});
    }
    for (std::size_t n=1;n<destinations.size();++n) *destinations[n]=control;
    *destinations.front()=std::move(control);
    p.reactions.emplace_back(Json::Object{{"id",id},{"target",target},{"tap",tap},{"feature",name},
      {"analysis_key",analysis.at("cache").at("key")},{"curve",curve},{"mapping",v}});
  }
}
Json reaction_explain(const Project &p,Rational t) {
  Json::Array out;
  for(auto &r:p.reactions) {
    const auto &id=str(r.at("id"),"/audio_reactions/id");
    Json point;
    if (auto beat=p.beat_reactions.find(id);beat!=p.beat_reactions.end()) {
      const auto sample=beat->second->at(t);
      point=Json::Object{{"time",t.json()},{"raw",sample.raw},{"value",sample.value}};
    } else {
      const auto &curve=std::get<Json::Array>(r.at("curve").value);
      const auto frame=std::min<std::int64_t>(curve.size()-1,ceiling(t*p.cadence));
      point=curve[frame];
    }
    out.emplace_back(Json::Object{{"id",id},{"target",r.at("target")},{"tap",r.at("tap")},{"feature",r.at("feature")},
      {"analysis_key",r.at("analysis_key")},{"point",std::move(point)},{"mapping",r.at("mapping")}});
  }
  return out;
}
double title_control(const Title &title,Rational t) {
  auto i=title.controls.find("scale");if(i==title.controls.end()) return 1;
  if (i->second.beat) return i->second.beat->at(t).value;
  const auto &keys=i->second.keys;auto it=std::upper_bound(keys.begin(),keys.end(),t,[](auto t,auto &k){return t<k.at;});
  return num(it==keys.begin() ? i->second.value:(it-1)->value,"/titles/scale",0.0625,16);
}
Json analyze_command(const Project &p,const std::string &tap,const std::filesystem::path &settings_file,const std::filesystem::path &cache) {
  auto config=settings_file.empty() ? Json(Json::Object{}):read_json(settings_file,1024*1024);
  if (!config.has("detector")) return analyze(p,tap,config,cache);
  fields(config,"/analysis",{"detector"});
  if (str(config.at("detector"),"/analysis/detector")!=recorded_beat_detector)
    bad("/analysis/detector","expected btrack-v1");
  auto index=index_recorded_beats(p,tap,cache);
  Json::Array events;
  for (const auto &beat:index.events) events.emplace_back(Json::Object{
    {"sample",beat.sample},{"time",Rational(beat.sample,index.rate).json()},{"bpm",beat.bpm}});
  return Json::Object{{"ok",true},{"algorithm",recorded_beat_detector},{"sample_rate",index.rate},
    {"tap",tap},{"settings",config},{"beat",Json::Object{{"abstained",events.empty()},{"events",std::move(events)}}},
    {"cache",std::move(index.cache)}};
}
}
