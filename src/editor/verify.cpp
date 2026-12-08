#include "delivery.h"
#include "render.h"
#include "verification_store.h"
#include "../engine/composition_tick.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <fstream>
#include <limits>
#include <numeric>
#include <optional>
extern "C" {
#include <libavutil/pixdesc.h>
}

namespace freej_edit {
namespace {
const Rational tick{1,1000};
std::string text(const Json &v) { return std::get<std::string>(v.value); }
std::int64_t number(const Json &v) { return std::get<std::int64_t>(v.value); }
Rational time(const Json &v) { return Rational(number(v.at("num")),number(v.at("den"))); }
Rational absolute(Rational r) { return r.num<0 ? Rational(-r.num,r.den) : r; }
double db(double value) { return 20*std::log10(value); }
Json db_value(double value) { return value>0 ? Json(db(value)) : Json(); }

// libavformat uses one demuxer name for both formats. The bounded EBML
// header distinguishes the actual WebM and Matroska document types.
std::string ebml_document_type(const std::filesystem::path &path) {
  std::ifstream input(path,std::ios::binary);
  std::array<unsigned char,4096> header;
  input.read(reinterpret_cast<char *>(header.data()),header.size());
  const auto available=std::size_t(input.gcount());
  std::size_t pos=0,limit=available;
  auto vint=[&](bool id) -> std::uint64_t {
    if (pos>=limit) return 0;
    const unsigned char first=header[pos];
    if (!first) return 0;
    unsigned char mask=128;
    std::size_t length=1;
    while (!(first&mask)) { mask>>=1; ++length; }
    if (length>limit-pos) return 0;
    std::uint64_t value=id ? first : first&(mask-1);
    ++pos;
    for (std::size_t i=1;i<length;++i) value=(value<<8)|header[pos++];
    return value;
  };
  if (vint(true)!=0x1a45dfa3) return {};
  const auto size=vint(false);
  if (size>available-pos) return {};
  limit=pos+size;
  while (pos<limit) {
    const auto id=vint(true),length=vint(false);
    if (!id || length>limit-pos) return {};
    if (id==0x4282) return {reinterpret_cast<const char *>(header.data()+pos),std::size_t(length)};
    pos+=length;
  }
  return {};
}

class Findings {
  Json::Array issues_;
  std::map<std::pair<std::string,std::string>,std::size_t> index_;
public:
  void add(const std::string &field,const std::string &message,const Json &at=Json()) {
    auto [existing,inserted]=index_.emplace(std::make_pair(field,message),issues_.size());
    if (inserted) {
      issues_.emplace_back(Json::Object{{"field",field},{"message",message},{"at",at},{"observations",1}});
    } else {
      auto &issue=std::get<Json::Object>(issues_[existing->second].value);
      issue["observations"]=number(issue.at("observations"))+1;
    }
  }
  bool empty() const { return issues_.empty(); }
  Json take() { return std::move(issues_); }
  std::int64_t count() const { return index_.size(); }
};

struct Biquad {
  const double b0,b1,b2,a1,a2;
  double z1=0,z2=0;
  double filter(double input) {
    const double y=input*b0+z1;
    z1=input*b1-y*a1+z2;
    z2=input*b2-y*a2;
    return y;
  }
};
struct ChannelMeter {
  Biquad shelf{1.53512485958697,-2.69169618940638,1.19839281085285,-1.69065929318241,0.73248077421585};
  Biquad highpass{1,-2,1,-1.99004745483398,0.99007225036621};
  std::array<double,12> history{};
};
// ITU-R BS.1770-5 Annexes 1 and 2, at 48 kHz. Phases 2 and 3
// reverse phases 1 and 0, respectively.
constexpr std::array peak_fir{
    std::array{0.001708984375,0.010986328125,-0.0196533203125,0.033203125,-0.0594482421875,0.1373291015625,
      0.97216796875,-0.102294921875,0.047607421875,-0.026611328125,0.014892578125,-0.00830078125},
    std::array{-0.0291748046875,0.029296875,-0.0517578125,0.089111328125,-0.16650390625,0.465087890625,
      0.77978515625,-0.2003173828125,0.1015625,-0.0582275390625,0.0330810546875,-0.0189208984375}};
class Loudness {
  std::vector<ChannelMeter> channels_;
  std::array<double,4> energy_{};
  VerificationStore<double> blocks_;
  std::int64_t samples_=0,peak_at_=0;
  double sample_peak_=0,true_peak_=0;
  void peak(ChannelMeter &channel,double input,std::int64_t sample) {
    std::move_backward(channel.history.begin(),channel.history.end()-1,channel.history.end());
    channel.history.front()=input;
    for (const auto &phase:peak_fir) {
      const auto a=std::inner_product(phase.begin(),phase.end(),channel.history.begin(),0.0);
      const auto b=std::inner_product(phase.begin(),phase.end(),channel.history.rbegin(),0.0);
      const auto value=std::max(std::abs(a),std::abs(b));
      if (value>true_peak_) { true_peak_=value; peak_at_=std::max<std::int64_t>(0,sample-6); }
    }
  }
public:
  explicit Loudness(int channels):channels_(channels) {}
  void feed(const float *pcm) {
    double power=0;
    for (std::size_t n=0;n<channels_.size();++n) {
      auto &channel=channels_[n];
      const double input=pcm[n],weighted=channel.highpass.filter(channel.shelf.filter(input));
      power+=weighted*weighted;
      sample_peak_=std::max(sample_peak_,std::abs(input));
      peak(channel,input,samples_);
    }
    energy_[(samples_/4800)%4]+=power;
    if (++samples_%4800==0) {
      if (samples_>=19200) blocks_.push_back(std::accumulate(energy_.begin(),energy_.end(),0.0)/19200);
      energy_[(samples_/4800)%4]=0;
    }
  }
  Json finish() {
    for (int i=0;i<11 && samples_>0;++i)
      for (auto &channel:channels_) peak(channel,0,samples_+i);
    auto average=[&](double gate) {
      double sum=0; std::size_t count=0;
      for (std::uint64_t i=0;i<blocks_.size();++i) {
        const auto power=blocks_[i];
        if (power>gate) { sum+=power; ++count; }
      }
      return count ? sum/count : 0;
    };
    const auto absolute_gate=std::pow(10.0,(-70+0.691)/10.0);
    const auto power=average(std::max(absolute_gate,average(absolute_gate)*0.1));
    return Json::Object{{"integrated_lufs",power>0 ? Json(-0.691+10*std::log10(power)) : Json()},
        {"true_peak_dbtp",db_value(true_peak_)},{"sample_peak_dbfs",db_value(sample_peak_)},
        {"true_peak_at",true_peak_>0 ? Rational(peak_at_,48000).json() : Json()},
        {"gating_blocks",std::int64_t(blocks_.size())}};
  }
};

// Relative power on a fixed sample grid provides a clock-independent content
// check for material with distinct transients. Steady material has no cue.
class Envelope {
  VerificationStore<double> bins_;
  int width_,filled_=0;
  double power_=0;
public:
  explicit Envelope(int rate):width_(std::max(1,rate/100)) {}
  void push(double value) {
    power_+=value;
    if (++filled_==width_) {
      bins_.push_back(std::sqrt(power_/width_));
      filled_=0; power_=0;
    }
  }
  const VerificationStore<double> &bins() const { return bins_; }
};
Json content_alignment(const Envelope &expected,const Envelope &delivered,Findings &findings) {
  const auto &a=expected.bins(),&b=delivered.bins();
  const auto n=std::min(a.size(),b.size());
  if (n<25) return Json();
  const auto baseline=[&](const VerificationStore<double> &v) {
    double sum=0;
    for (std::uint64_t i=0;i<n;++i) sum+=v[i];
    return sum/n;
  };
  const auto ma=baseline(a),mb=baseline(b);
  const auto correlate=[&](int lag) {
    double cross=0,aa=0,bb=0;
    for (std::size_t i=12;i<n-12;++i) {
      const double x=a[i]-ma,y=b[i+lag]-mb;
      cross+=x*y; aa+=x*x; bb+=y*y;
    }
    return aa>1e-5 && bb>1e-5 ? cross/std::sqrt(aa*bb) : 0;
  };
  const double zero=correlate(0);
  double best=zero;
  int lag=0;
  for (int i=-12;i<=12;++i) {
    const double score=correlate(i);
    if (score>best+0.001) { best=score; lag=i; }
  }
  if (best<0.7) return Json();
  // Avoid assigning a delay to periodic or slow-varying material where the
  // unshifted envelope fits almost as well as the best shifted envelope.
  if (best-zero<0.1) lag=0;
  if (std::abs(lag)>2) findings.add("/audio/sync","decoded audio envelope is offset from the composed picture clock");
  return Json::Object{{"resolution_ms",10},{"audio_lag_ms",lag*10},{"correlation_at_zero",zero}};
}

struct AudioObservation {
  AudioData data;
  std::int64_t samples=0;
  Json report;
};
AudioObservation observe_audio(const MediaInfo &media,const Project &p,bool webm,Findings &issues) {
  AudioObservation result;
  const auto channels=delivery_channels(p);
  const auto &stream=media.streams[1];
  if (text(stream.at("codec"))!=(webm ? "opus" : "pcm_f32le"))
    issues.add("/audio/codec","audio codec differs from the delivery preset");
  if (number(stream.at("sample_rate"))!=p.sample_rate || number(stream.at("channels"))!=channels)
    issues.add("/audio/format","audio sample rate or channel count differs from the project");
  const auto duration=p.finish-p.begin;
  const auto samples=p.request(p.output_count()-1).end_sample;
  AudioStreamReader reader(media.path,1,samples+p.sample_rate);
  const bool meter_available=p.sample_rate==48000 && channels<=2;
  Loudness meter(meter_available ? channels : 0);
  Rational next;
  bool first=true;
  AudioBlock block;
  while (reader.next(block)) {
    if (block.channels!=channels || block.sample_rate!=p.sample_rate)
      throw Error("verification_failed","/audio/format","audio geometry changed during decoding");
    if (!first && !(next==block.begin))
      issues.add("/audio/clock","gap in decoded audio sample clock",block.begin.json());
    first=false;
    next=block.begin+Rational(block.count(),p.sample_rate);
    result.samples+=block.count();
    if (meter_available)
      for (std::int64_t pos=0;pos<block.count();++pos) meter.feed(block.samples.data()+pos*channels);
  }
  const auto audio=reader.summary();
  const auto offset=audio.origin;
  if (result.samples!=samples)
    issues.add("/audio/duration","decoded sample count differs from the exact project interval",next.json());
  if (tick<absolute(offset)) issues.add("/audio/sync","decoded audio start is offset from the picture clock",offset.json());
  if (tick+Rational(1,p.sample_rate)<absolute(audio.end-duration))
    issues.add("/audio/sync","decoded audio endpoint differs from the project endpoint",audio.end.json());
  if (webm && (audio.leading_discard!=number(stream.at("initial_padding")) || audio.leading_discard!=312))
    issues.add("/audio/encoder_delay","Opus pre-skip differs from the preset's 312-sample lookahead");
  result.report=Json::Object{{"stream",stream},{"first_sample_time",offset.json()},{"end_time",audio.end.json()},
      {"decoded_samples",result.samples},{"expected_samples",samples},{"leading_discard_samples",audio.leading_discard},
      {"trailing_discard_samples",audio.trailing_discard},{"meter",meter_available ? meter.finish() : Json()}};
  result.data=audio;
  return result;
}

struct Activity {
  std::int64_t planned=0,unexpected=0;
  Json first_planned,first_unexpected;
  void count(bool expected,bool actual,Rational at) {
    if (actual && expected) { if (!planned++) first_planned=at.json(); }
    if (actual && !expected) { if (!unexpected++) first_unexpected=at.json(); }
  }
  Json report() const {
    return Json::Object{{"intentional_frames",planned},{"first_intentional",first_planned},
        {"unexpected_frames",unexpected},{"first_unexpected",first_unexpected}};
  }
};
struct Content {
  Activity black,silence;
  Json first,last;
  Json sync,picture_content;
  std::optional<Rational> picture_lag;
  std::int64_t frames=0;
  Rational first_begin,video_end;
  explicit Content(const Project &p):expected(p.sample_rate),delivered(p.sample_rate) {}
  Envelope expected,delivered;
};

struct PictureSample {
  std::int64_t frame;
  Rational expected_at,delivered_at;
  double expected_luma,delivered_luma;
};

struct Pulse {
  std::optional<PictureSample> sample;
  double change=0;
};

Pulse distinct_pulse(const VerificationStore<PictureSample> &samples,double PictureSample::*luma) {
  Pulse best;
  double next=0;
  for (std::size_t i=1;i+1<samples.size();++i) {
    const auto change=samples[i].*luma-(samples[i-1].*luma+samples[i+1].*luma)/2;
    const auto strength=std::abs(change);
    if (strength>std::abs(best.change)) {
      next=std::abs(best.change);
      best={samples[i],change};
    } else next=std::max(next,strength);
  }
  // Require a large local pulse and one clear winner. A steady image or
  // repeated/ambiguous cues cannot provide a content timing measurement.
  constexpr double minimum_pulse=24;
  if (std::abs(best.change)<minimum_pulse || std::abs(best.change)<1.35*next) return {};
  return best;
}

Json picture_alignment(const VerificationStore<PictureSample> &samples,std::optional<Rational> &lag,Findings &issues) {
  const auto expected=distinct_pulse(samples,&PictureSample::expected_luma);
  const auto delivered=distinct_pulse(samples,&PictureSample::delivered_luma);
  if (!expected.sample || !delivered.sample || (expected.change>0)!=(delivered.change>0)) return {};
  lag=delivered.sample->delivered_at-expected.sample->expected_at;
  if (tick<absolute(*lag))
    issues.add("/video/sync","decoded picture cue is offset from the composed picture clock",delivered.sample->delivered_at.json());
  return Json::Object{{"expected_frame",expected.sample->frame},{"delivered_frame",delivered.sample->frame},
      {"expected_at",expected.sample->expected_at.json()},{"delivered_at",delivered.sample->delivered_at.json()},
      {"lag",lag->json()},{"timestamp_quantum",tick.json()}};
}

void compare_audio(const std::vector<float> &expected,AudioStreamReader &reader,AudioBlock &decoded,
                   std::size_t &block_offset,int channels,bool webm,Rational at,Content &content,Findings &issues) {
  double actual_peak=0,expected_peak=0;
  bool mismatch=false;
  for (std::size_t i=0;i<expected.size();) {
    if (block_offset==decoded.samples.size()) {
      if (!reader.next(decoded)) return;
      block_offset=0;
    }
    if (decoded.channels!=channels)
      throw Error("verification_failed","/audio/format","audio geometry changed during decoding");
    const auto &block=decoded.samples;
    double actual_power=0,expected_power=0;
    for (int ch=0;ch<channels;++ch,++i,++block_offset) {
      const auto actual=block[block_offset],wanted=expected[i];
      actual_peak=std::max(actual_peak,double(std::abs(actual)));
      expected_peak=std::max(expected_peak,double(std::abs(wanted)));
      actual_power+=double(actual)*actual; expected_power+=double(wanted)*wanted;
      mismatch|=!webm && std::bit_cast<std::uint32_t>(actual)!=std::bit_cast<std::uint32_t>(wanted);
    }
    content.expected.push(expected_power/channels);
    content.delivered.push(actual_power/channels);
  }
  if (mismatch) issues.add("/audio/pcm","decoded PCM differs from the lossless reference",at.json());
  // A lossy decoder can ring briefly either side of a cut. Allow its floor
  // when labelling intentional silence; require a clear expected signal when
  // classifying an unexpected dropout.
  content.silence.count(expected_peak<0.001,actual_peak<0.003 && (expected_peak<0.001 || expected_peak>0.01),at);
}

Content compare_content(const MediaInfo &media,const Project &p,const DeliveryVideo &settings,
                        bool has_audio,bool webm,Findings &issues) {
  freej_engine::CompositionOptions options;
  options.workers=4;
  options.request_at=[&](std::int64_t n,const auto &r) { return p.request(n,r.epoch); };
  freej_engine::CompositionClock reference({delivery_source(p,webm)},
      {{unsigned(p.width),unsigned(p.height),{0}}},options);
  Content result(p);
  std::size_t block_offset=0;
  std::unique_ptr<AudioStreamReader> audio;
  if (has_audio) audio=std::make_unique<AudioStreamReader>(media.path,1,p.request(p.output_count()-1).end_sample+p.sample_rate);
  AudioBlock decoded;
  VerificationStore<PictureSample> picture_samples;
  double max_luma_error=0;
  constexpr double luma_error_limit=16;
  constexpr std::array luma_weights{54,183,19}; // BT.709 luma coefficients scaled to sum to 256.
  stream_delivery_pictures(media.path,0,webm,p.output_count()+1,[&](const FrameStamp &stamp,const VideoPicture &picture) {
    if (!result.frames) result.first_begin=stamp.begin;
    ++result.frames;
    result.video_end=stamp.end;
    if (stamp.index>=p.output_count()) return;
    const auto frame=p.request(stamp.index);
    if (tick<absolute(stamp.begin-frame.begin))
      issues.add("/video/clock","decoded picture is off the expected presentation clock",stamp.begin.json());
    const auto composed=reference.evaluate(frame);
    const auto &pixels=composed->views.front()->pixels;
    if (picture.width!=settings.width || picture.height!=settings.height)
      throw Error("verification_failed","/video/dimensions","video raster changes during decode");
    std::int64_t expected_sum=0,actual_sum=0,expected_luma=0,actual_luma=0,tile_luma_error=0;
    bool mismatch=false;
    // Compare coarse tile averages across the raster so edge ringing and
    // 4:2:0 chroma sampling have little influence on lossy verification.
    const int tile_width=webm ? (picture.width+7)/8 : picture.width;
    const int tile_height=webm ? (picture.height+7)/8 : picture.height;
    for (int top=0;top<picture.height;top+=tile_height) for (int left=0;left<picture.width;left+=tile_width) {
      const auto bottom=std::min(top+tile_height,picture.height);
      const auto right=std::min(left+tile_width,picture.width);
      std::int64_t expected_tile=0,actual_tile=0;
      for (int y=top;y<bottom;++y) for (int x=left;x<right;++x) {
        const auto pixel=pixels[delivery_pixel(settings,x,y)];
        const auto *actual=picture.rgb.data()+(std::size_t(y)*picture.width+x)*3;
        for (int c=0;c<3;++c) {
          const auto expected=(pixel>>(16-8*c))&255;
          expected_sum+=expected; actual_sum+=actual[c];
          if (webm) {
            expected_tile+=expected*luma_weights[c];
            actual_tile+=actual[c]*luma_weights[c];
          } else mismatch|=actual[c]!=expected;
        }
      }
      expected_luma+=expected_tile; actual_luma+=actual_tile;
      tile_luma_error+=std::abs(actual_tile-expected_tile);
    }
    if (webm) {
      const auto weight=double(picture.width)*picture.height*256;
      const auto error=tile_luma_error/weight;
      max_luma_error=std::max(max_luma_error,error);
      if (error>luma_error_limit)
        issues.add("/video/content","decoded picture differs from the composed frame in coarse luma",stamp.begin.json());
      picture_samples.push_back({stamp.index,frame.begin,stamp.begin,expected_luma/weight,actual_luma/weight});
    }
    if (mismatch) issues.add("/video/pixels","decoded RGB differs from the lossless reference",stamp.begin.json());
    const auto mean=double(actual_sum)/picture.rgb.size(),expected_mean=double(expected_sum)/picture.rgb.size();
    result.black.count(expected_mean<=4,mean<=4 && (expected_mean<=4 || expected_mean>8),stamp.begin);
    {
      Json edge=Json::Object{{"frame",stamp.index},{"pts",stamp.pts},{"begin",stamp.begin.json()},
          {"end",stamp.end.json()},{"mean_rgb",mean},{"rgb24_sha256",digest_bytes(picture.rgb.data(),picture.rgb.size())}};
      if (stamp.index==0) result.first=edge;
      result.last=std::move(edge);
    }
    if (audio)
      compare_audio(composed->audio.samples,*audio,decoded,block_offset,composed->audio.channels,webm,stamp.begin,result,issues);
  });
  if (result.black.unexpected) issues.add("/video/black","unexpected black frames",result.black.first_unexpected);
  if (result.silence.unexpected) issues.add("/audio/silence","unexpected silent frame spans",result.silence.first_unexpected);
  result.sync=content_alignment(result.expected,result.delivered,issues);
  if (webm) result.picture_content=Json::Object{{"max_tile_mean_luma_error",max_luma_error},
      {"mean_luma_error_limit",luma_error_limit},{"cue",picture_alignment(picture_samples,result.picture_lag,issues)}};
  return result;
}
}

Json verify_delivery(const Project &p,const std::filesystem::path &artifact,const std::string &requested_target) {
  std::error_code ec;
  const auto size=std::filesystem::file_size(artifact,ec);
  if (ec || size==0 || size>std::uintmax_t(std::numeric_limits<std::int64_t>::max()))
    throw Error("verification_failed","/output","expected a nonempty local delivery with a signed 64-bit file size");
  if (p.width>4096 || p.height>4096)
    throw Error("unavailable_capability","/project","verification supports rasters up to 4096 pixels per side");
  if (p.output_count()<=0 || p.output_count()==std::numeric_limits<std::int64_t>::max())
    throw Error("unavailable_capability","/project","verification frame count exceeds signed 64-bit bounds");
  const auto container=ebml_document_type(artifact);
  if (container!="webm" && container!="matroska")
    throw Error("verification_failed","/output/container","expected a WebM or Matroska delivery");
  Json metadata;
  const auto media=inspect(artifact,&metadata);
  if (text(metadata.at("format"))!="matroska,webm" || metadata.at("preset").null())
    throw Error("verification_failed","/output/preset","expected a tagged FreeJ delivery");
  const auto preset=delivery_preset(text(metadata.at("preset")));
  const bool webm=preset==DeliveryPreset::webm_sdr;
  if (container!=(webm ? "webm" : "matroska"))
    throw Error("verification_failed","/output/container","container document type differs from the delivery preset");
  const std::string target=requested_target.empty() ? (webm ? "web" : "technical") : requested_target;
  if (target!="web" && target!="technical")
    throw Error("invalid_request","/target","expected web or technical");
  const auto settings=validate_delivery(p,preset);
  const bool legacy=metadata.at("identity_version").null();
  if (!legacy && text(metadata.at("identity_version"))!="2")
    throw Error("verification_failed","/output/identity_version","unsupported delivery identity version");
  if (legacy) {
    // Earlier tags identify only the saved default. Never infer a different
    // layout from its raster: distinct layouts may have identical dimensions.
    if (p.sequence && p.document.has("default_layout") &&
        p.layout().id!=text(p.document.at("default_layout")))
      throw Error("verification_failed","/output/layout","earlier deliveries can verify only the saved default layout");
  } else if (metadata.at("view").null() || text(metadata.at("view"))!=p.picture_view().dump())
    throw Error("verification_failed","/output/layout","delivery layout differs from the selected project view");
  const auto identity=legacy ? legacy_delivery_identity(p):delivery_identity(p);
  if (metadata.at("identity_sha256").null() || text(metadata.at("identity_sha256"))!=identity_digest(identity))
    throw Error("verification_failed","/output/project_identity","delivery was rendered from a different project, asset, font or effect build");
  Findings issues;
  const auto duration=p.finish-p.begin;
  const bool has_audio=delivery_channels(p)>0;
  if (has_audio && p.request(p.output_count()-1).end_sample>std::numeric_limits<std::int64_t>::max()-p.sample_rate)
    throw Error("unavailable_capability","/audio/duration","verification sample count exceeds signed 64-bit bounds");
  if (has_audio && std::uint64_t(ceiling(std::min(duration,Rational(p.cadence.den,p.cadence.num))*Rational(p.sample_rate)))>
      64*1024*1024/sizeof(float)/delivery_channels(p))
    throw Error("unavailable_capability","/audio","verification PCM window exceeds 64 MiB; use a higher picture cadence");
  if (media.streams.empty() || text(media.streams[0].at("type"))!="video")
    throw Error("verification_failed","/video/stream","missing primary video stream");
  if (has_audio && (media.streams.size()<2 || text(media.streams[1].at("type"))!="audio"))
    throw Error("verification_failed","/audio/stream","project requires a second, audio stream");
  if (media.streams.size()!=(has_audio ? 2 : 1))
    throw Error("verification_failed","/output/streams","unexpected additional stream");
  const auto &video=media.streams[0];
  if (text(video.at("codec"))!=(webm ? "vp9" : "ffv1"))
    throw Error("verification_failed","/video/codec","video codec differs from the delivery preset");
  if (number(video.at("width"))!=settings.width || number(video.at("height"))!=settings.height)
    throw Error("verification_failed","/video/dimensions","video raster differs from the project");
  const auto &color=video.at("color");
  if (webm) {
    if (text(video.at("pixel_format"))!="yuv420p") issues.add("/video/pixel_format","expected 8-bit 4:2:0");
    if (text(color.at("range"))!="tv") issues.add("/video/color/range","expected limited-range video");
    if (text(color.at("space"))!="bt709") issues.add("/video/color/matrix","expected BT.709 matrix");
    if (text(color.at("primaries"))!=av_color_primaries_name(settings.primaries)) issues.add("/video/color/primaries","primaries differ from preset");
    if (text(color.at("transfer"))!=av_color_transfer_name(settings.transfer)) issues.add("/video/color/transfer","transfer differs from preset");
    auto aspect=time(video.at("sample_aspect"));
    if (aspect.num==0) aspect=Rational(1);
    if (!(aspect==settings.sample_aspect)) issues.add("/video/sample_aspect","sample aspect differs from the resolved display geometry");
    if (video.at("rotation_degrees").null() || std::get<double>(video.at("rotation_degrees").value)!=0)
      issues.add("/video/rotation","display rotation must be baked into the raster");
  }
  const auto &container_duration=metadata.at("duration");
  // WebM records packet duration before final Opus discard, up to 20 ms.
  if (container_duration.null() || (webm && has_audio ? Rational(21,1000) : tick)<absolute(time(container_duration)-duration))
    issues.add("/output/duration","container duration differs from the delivery interval");
  AudioObservation audio;
  if (has_audio) {
    audio=observe_audio(media,p,webm,issues);
    if (target=="web") {
      const auto &meter=audio.report.at("meter");
      if (meter.null()) issues.add("/audio/loudness","the web target requires 48 kHz mono/stereo metering");
      else {
        const auto &loudness=meter.at("integrated_lufs"),&peak=meter.at("true_peak_dbtp");
        if (loudness.null() || std::abs(std::get<double>(loudness.value)+16)>2)
          issues.add("/audio/loudness","integrated loudness is outside -16 +/- 2 LUFS");
        if (!peak.null() && std::get<double>(peak.value)>-1)
          issues.add("/audio/true_peak","true peak exceeds -1 dBTP",meter.at("true_peak_at"));
      }
    }
  }
  auto content=compare_content(media,p,settings,has_audio,webm,issues);
  const auto video_end=content.video_end;
  if (content.frames!=p.output_count())
    issues.add("/video/duration","decoded frame count differs from the project",video_end.json());
  if (tick<absolute(video_end-duration))
    issues.add("/video/duration","decoded final picture ends outside the project interval",video_end.json());
  const auto check_identity=digest_file(media.path);
  if (check_identity!=media.digest)
    throw Error("verification_failed","/output","artifact changed while it was being verified");
  check_delivery_inputs(p);
  if (!legacy && identity_digest(delivery_identity(p))!=identity_digest(identity))
    throw Error("verification_failed","/layout","layout inputs changed during verification");
  Json relative_lag;
  if (content.picture_lag && !content.sync.null())
    relative_lag=(Rational(number(content.sync.at("audio_lag_ms")),1000)-*content.picture_lag).json();
  return Json::Object{{"ok",issues.empty()},{"version",1},{"preset",delivery_name(preset)},
      {"target",Json::Object{{"id",target},{"integrated_lufs",target=="web" ? Json(-16) : Json()},
          {"tolerance_lu",target=="web" ? Json(2) : Json()},{"max_dbtp",target=="web" ? Json(-1) : Json()}}},
      {"artifact",Json::Object{{"path",media.path.string()},{"bytes",std::int64_t(size)},{"sha256",media.digest},
          {"container",container},{"duration",container_duration}}},
      {"identity",identity},{"identity_version",legacy ? 1:2},{"view",p.picture_view()},{"expected_duration",duration.json()},
      {"video",Json::Object{{"stream",video},{"decoded_frames",content.frames},{"expected_frames",p.output_count()},
          {"end_time",video_end.json()},{"first",content.first},{"last",content.last},{"black",content.black.report()},
          {"content",content.picture_content}}},
      {"audio",audio.report},{"silence",has_audio ? content.silence.report() : Json()},
      {"av_sync",has_audio && content.frames ? Json(Json::Object{
          {"start_delta",(audio.data.origin-content.first_begin).json()},
          {"end_delta",(audio.data.end-video_end).json()},{"content",content.sync},
          {"audio_minus_picture_content_lag",relative_lag}}) : Json()},
      {"issue_count",issues.count()},{"issues",issues.take()}};
}
}
