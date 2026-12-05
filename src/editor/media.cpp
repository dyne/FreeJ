#include "media.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <fstream>
#include <functional>
#include <iomanip>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/error.h>
#include <libavutil/pixdesc.h>
#include <libavutil/sha.h>
#include <libavutil/intreadwrite.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace freej_edit {
namespace {
using Wide = __int128;
Wide gcd(Wide a, Wide b) { if (a<0) a=-a; while (b) { Wide r=a%b; a=b; b=r; } return a; }
Rational reduced(Wide n, Wide d) {
  if (d<=0) throw Error("invalid_request","","time denominator must be positive");
  auto g=gcd(n,d); n/=g; d/=g;
  constexpr auto max=std::numeric_limits<std::int64_t>::max();
  if (n < -Wide(max) || n > max || d > max)
    throw Error("invalid_request","","rational arithmetic exceeds signed 64-bit bounds");
  Rational result; result.num=std::int64_t(n); result.den=std::int64_t(d); return result;
}
template<typename T, void (*Release)(T **)>
struct Releaser { void operator()(T *value) const { Release(&value); } };
using Input=std::unique_ptr<AVFormatContext,Releaser<AVFormatContext,avformat_close_input>>;
using Codec=std::unique_ptr<AVCodecContext,Releaser<AVCodecContext,avcodec_free_context>>;
using Packet=std::unique_ptr<AVPacket,Releaser<AVPacket,av_packet_free>>;
using Frame=std::unique_ptr<AVFrame,Releaser<AVFrame,av_frame_free>>;
using Resampler=std::unique_ptr<SwrContext,Releaser<SwrContext,swr_free>>;
using Scaler=std::unique_ptr<SwsContext,decltype(&sws_freeContext)>;

[[noreturn]] void fail(const char *operation, int status, const std::string &field="/file") {
  if (status==AVERROR_EXIT) throw Error("interrupted",field,"media preparation interrupted");
  char text[AV_ERROR_MAX_STRING_SIZE]; av_strerror(status,text,sizeof(text));
  throw Error("media_error",field,std::string(operation)+": "+text);
}
Input open(const std::filesystem::path &path,const std::function<bool()> *cancelled=nullptr) {
  std::error_code ec;
  if (!std::filesystem::is_regular_file(path,ec))
    throw Error("invalid_request","/file","expected a readable local regular file");
  AVFormatContext *raw=avformat_alloc_context();
  if (!raw) throw std::bad_alloc();
  if (cancelled) {
    raw->interrupt_callback.callback=[](void *opaque) noexcept -> int {
      try { const auto &stop=*static_cast<const std::function<bool()> *>(opaque); return stop && stop(); }
      catch (...) { return 1; }
    };
    raw->interrupt_callback.opaque=const_cast<std::function<bool()> *>(cancelled);
  }
  AVDictionary *options=nullptr;
  av_dict_set(&options,"protocol_whitelist","file",0);
  int status=avformat_open_input(&raw,path.c_str(),nullptr,&options);
  av_dict_free(&options);
  if (status<0) fail("open media",status);
  Input input(raw);
  status=avformat_find_stream_info(input.get(),nullptr);
  if (status<0) fail("inspect streams",status);
  return input;
}
std::string hash(const std::filesystem::path &path) {
  std::unique_ptr<AVSHA,decltype(&av_free)> sha(av_sha_alloc(),av_free);
  if (!sha || av_sha_init(sha.get(),256)<0) throw std::bad_alloc();
  std::ifstream in(path,std::ios::binary);
  std::array<unsigned char,65536> bytes;
  while (in) {
    in.read(reinterpret_cast<char *>(bytes.data()),bytes.size());
    av_sha_update(sha.get(),bytes.data(),in.gcount());
  }
  if (!in.eof()) throw Error("media_error","/file","could not read complete source identity");
  std::array<unsigned char,32> digest;
  av_sha_final(sha.get(),digest.data());
  std::ostringstream result;
  for (auto v:digest) result<<std::hex<<std::setw(2)<<std::setfill('0')<<int(v);
  return result.str();
}
Json ticks(std::int64_t value) { return value==AV_NOPTS_VALUE ? Json() : Json(value); }

// Every consumer sees reordered presentation frames, including delayed frames
// released by decoder drain. Returning true stops only after a complete frame.
void decode(const std::filesystem::path &path,int index,std::optional<std::int64_t> seek,
            const std::function<bool(const AVFrame &,const AVStream &)> &consume,
            const std::function<bool()> &cancelled={}) {
  auto checkpoint=[&] { if (cancelled && cancelled()) fail("decode media",AVERROR_EXIT); };
  checkpoint();
  auto input=open(path,&cancelled);
  if (index<0 || unsigned(index)>=input->nb_streams)
    throw Error("invalid_request","/stream","stream index is outside the source");
  auto *stream=input->streams[index];
  const auto *decoder=avcodec_find_decoder(stream->codecpar->codec_id);
  if (!decoder) throw Error("unavailable_capability","/stream","selected decoder is unavailable");
  Codec codec(avcodec_alloc_context3(decoder));
  Packet packet(av_packet_alloc()); Frame frame(av_frame_alloc());
  if (!codec || !packet || !frame) throw std::bad_alloc();
  int status=avcodec_parameters_to_context(codec.get(),stream->codecpar);
  if (status<0) fail("copy decoder parameters",status);
  codec->pkt_timebase=stream->time_base;
  if (stream->codecpar->codec_type==AVMEDIA_TYPE_AUDIO)
    codec->flags2|=AV_CODEC_FLAG2_SKIP_MANUAL;
  if ((status=avcodec_open2(codec.get(),decoder,nullptr))<0) fail("open decoder",status);
  if (seek) {
    status=av_seek_frame(input.get(),index,*seek,AVSEEK_FLAG_BACKWARD);
    if (status<0) fail("seek earlier decode point",status);
    avcodec_flush_buffers(codec.get());
  }
  auto receive=[&]() {
    int result;
    while ((result=avcodec_receive_frame(codec.get(),frame.get()))>=0) {
      checkpoint();
      bool done=consume(*frame,*stream); av_frame_unref(frame.get());
      if (done) return true;
    }
    if (result!=AVERROR(EAGAIN) && result!=AVERROR_EOF) fail("receive decoded frame",result);
    return false;
  };
  while ((status=av_read_frame(input.get(),packet.get()))>=0) {
    checkpoint();
    if (packet->stream_index==index) {
      int sent=avcodec_send_packet(codec.get(),packet.get());
      if (sent<0) fail("send media packet",sent);
      if (receive()) return;
    }
    av_packet_unref(packet.get());
  }
  if (status!=AVERROR_EOF) fail("read media",status);
  status=avcodec_send_packet(codec.get(),nullptr);
  if (status<0) fail("drain decoder",status);
  receive();
}
enum class PictureColor { legacy, measurement, delivery };
void fill_picture(VideoPicture &picture,const AVFrame &frame,PictureColor color,const AVCodecParameters *stream=nullptr) {
  if (frame.width<=0 || frame.height<=0 || frame.width>16384 || frame.height>16384)
    throw Error("unavailable_capability","/frame","unsupported source picture dimensions");
  picture.width=frame.width; picture.height=frame.height;
  picture.rgb.resize(std::size_t(frame.width)*frame.height*3);
  Scaler scaler(sws_getContext(frame.width,frame.height,static_cast<AVPixelFormat>(frame.format),
      frame.width,frame.height,AV_PIX_FMT_RGB24,SWS_BICUBIC|SWS_BITEXACT,nullptr,nullptr,nullptr),sws_freeContext);
  if (!scaler) throw Error("unavailable_capability","/frame","source pixel conversion unavailable");
  if(color!=PictureColor::legacy) {
    const bool delivery=color==PictureColor::delivery;
    const char *field=delivery ? "/video/color" : "/boundaries/video";
    const auto transfer=stream && frame.color_trc==AVCOL_TRC_UNSPECIFIED ? stream->color_trc : frame.color_trc;
    const auto matrix=stream && frame.colorspace==AVCOL_SPC_UNSPECIFIED ? stream->color_space : frame.colorspace;
    const auto range=stream && frame.color_range==AVCOL_RANGE_UNSPECIFIED ? stream->color_range : frame.color_range;
    if(transfer==AVCOL_TRC_SMPTE2084 || transfer==AVCOL_TRC_ARIB_STD_B67)
      throw Error("unavailable_capability",field,"HDR pictures require an SDR conversion");
    if(matrix!=AVCOL_SPC_UNSPECIFIED && matrix!=AVCOL_SPC_RGB &&
        matrix!=AVCOL_SPC_BT709 && matrix!=AVCOL_SPC_BT470BG &&
        matrix!=AVCOL_SPC_SMPTE170M && matrix!=AVCOL_SPC_BT2020_NCL)
      throw Error("unavailable_capability",field,"unsupported source color matrix");
    const int space=matrix==AVCOL_SPC_BT709 ? SWS_CS_ITU709 :
        matrix==AVCOL_SPC_BT2020_NCL ? SWS_CS_BT2020 : SWS_CS_ITU601;
    auto *description=av_pix_fmt_desc_get(static_cast<AVPixelFormat>(frame.format));
    const bool rgb=description && (description->flags&AV_PIX_FMT_FLAG_RGB);
    if(delivery && (!description || description->comp[0].depth>8 || frame.width>4096 || frame.height>4096 ||
        (frame.color_primaries!=AVCOL_PRI_UNSPECIFIED && frame.color_primaries!=stream->color_primaries &&
         !(stream->color_primaries==AVCOL_PRI_UNSPECIFIED && frame.color_primaries==AVCOL_PRI_BT709)) ||
        (frame.color_trc!=AVCOL_TRC_UNSPECIFIED && frame.color_trc!=stream->color_trc &&
         !(stream->color_trc==AVCOL_TRC_UNSPECIFIED && frame.color_trc==AVCOL_TRC_BT709))))
      throw Error("unavailable_capability",field,"decoded picture exceeds the SDR raster limits or changes primaries or transfer");
    int full=rgb || range==AVCOL_RANGE_JPEG;
    auto coefficients=sws_getCoefficients(space);
    if(sws_setColorspaceDetails(scaler.get(),coefficients,full,coefficients,1,0,1<<16,1<<16)<0)
      throw Error("unavailable_capability",field,"cannot normalize source pixel range");
    picture.measurement_metadata=Json::Object{{"pixel_format",av_get_pix_fmt_name(static_cast<AVPixelFormat>(frame.format))},
      {"range",av_color_range_name(frame.color_range)},{"space",av_color_space_name(frame.colorspace)},
      {"transfer",av_color_transfer_name(frame.color_trc)},{"normalized_range","full RGB 0..255"},
      {"matrix",space},{"range_assumed",!rgb && frame.color_range==AVCOL_RANGE_UNSPECIFIED},
      {"matrix_assumed",!rgb && frame.colorspace==AVCOL_SPC_UNSPECIFIED},
      {"crop_left",std::int64_t(frame.crop_left)},{"crop_top",std::int64_t(frame.crop_top)},
      {"crop_right",std::int64_t(frame.crop_right)},{"crop_bottom",std::int64_t(frame.crop_bottom)}};
  }
  std::uint8_t *output[]={picture.rgb.data(),nullptr,nullptr,nullptr};
  int strides[]={frame.width*3,0,0,0};
  int rows=sws_scale(scaler.get(),frame.data,frame.linesize,0,frame.height,output,strides);
  if (rows!=frame.height) throw Error("media_error","/frame","pixel conversion did not produce a complete picture");
}
}

Rational::Rational(std::int64_t n,std::int64_t d) {
  if (d<=0 || n==std::numeric_limits<std::int64_t>::min())
    throw Error("invalid_request","","invalid rational bounds or denominator");
  auto g=gcd(n,d); num=std::int64_t(n/g); den=std::int64_t(d/g);
}
Rational operator+(Rational a,Rational b) { return reduced(Wide(a.num)*b.den+Wide(b.num)*a.den,Wide(a.den)*b.den); }
Rational operator-(Rational a,Rational b) { return reduced(Wide(a.num)*b.den-Wide(b.num)*a.den,Wide(a.den)*b.den); }
Rational operator*(Rational a,Rational b) { return reduced(Wide(a.num)*b.num,Wide(a.den)*b.den); }
bool operator<(Rational a,Rational b) { return Wide(a.num)*b.den<Wide(b.num)*a.den; }
bool operator==(Rational a,Rational b) { return a.num==b.num && a.den==b.den; }
std::int64_t ceiling(Rational value) {
  return value.num/value.den+(value.num>0 && value.num%value.den!=0);
}

Json FrameStamp::json() const {
  return Json::Object{{"index",index},{"pts",pts},{"duration",duration},
      {"time_base",time_base.json()},{"begin",begin.json()},{"end",end.json()},
      {"key_frame",key_frame}};
}

MediaInfo inspect(const std::filesystem::path &path) {
  return inspect(path,nullptr);
}
MediaInfo inspect(const std::filesystem::path &path,Json *format_metadata) {
  auto input=open(path);
  MediaInfo info;
  info.path=std::filesystem::canonical(path);
  info.digest=hash(path);
  const auto tag=[&](const char *key) -> Json {
    const auto *entry=av_dict_get(input->metadata,key,nullptr,0);
    return entry ? Json(entry->value) : Json();
  };
  if (format_metadata) *format_metadata=Json::Object{{"format",input->iformat->name},
      {"duration",input->duration==AV_NOPTS_VALUE ? Json() : Rational(input->duration,AV_TIME_BASE).json()},
      {"preset",tag("FREEJ_DELIVERY_PRESET")},{"identity_sha256",tag("FREEJ_DELIVERY_IDENTITY")}};
  for (unsigned i=0;i<input->nb_streams;++i) {
    auto *s=input->streams[i]; auto *p=s->codecpar;
    const char *type=av_get_media_type_string(p->codec_type);
    Json::Object result{{"id","stream-"+std::to_string(i)},{"index",int(i)},
        {"type",type},{"codec",avcodec_get_name(p->codec_id)},
        {"decodable",avcodec_find_decoder(p->codec_id)!=nullptr},
        {"time_base",Rational(s->time_base.num,s->time_base.den).json()},
        {"start_pts",ticks(s->start_time)},{"duration_pts",ticks(s->duration)}};
    result["start"]=s->start_time==AV_NOPTS_VALUE ? Json() : (Rational(s->start_time)*Rational(s->time_base.num,s->time_base.den)).json();
    if (p->codec_type==AVMEDIA_TYPE_VIDEO) {
      if (info.first_video<0) info.first_video=int(i);
      auto aspect=av_guess_sample_aspect_ratio(input.get(),s,nullptr);
      auto *matrix=av_packet_side_data_get(p->coded_side_data,p->nb_coded_side_data,AV_PKT_DATA_DISPLAYMATRIX);
      double angle=matrix && matrix->size>=9*sizeof(std::int32_t) ? av_display_rotation_get(reinterpret_cast<const std::int32_t *>(matrix->data)) : 0;
      result.insert({{"width",p->width},{"height",p->height},
          {"frame_rate",Rational(s->avg_frame_rate.num,s->avg_frame_rate.den ? s->avg_frame_rate.den : 1).json()},
          {"sample_aspect",Rational(aspect.num,aspect.den ? aspect.den : 1).json()},
          {"rotation_degrees",std::isfinite(angle) ? Json(angle) : Json()},
          {"pixel_format",av_get_pix_fmt_name(static_cast<AVPixelFormat>(p->format))},
          {"color",Json::Object{{"range",av_color_range_name(p->color_range)},
              {"space",av_color_space_name(p->color_space)},
              {"primaries",av_color_primaries_name(p->color_primaries)},
              {"transfer",av_color_transfer_name(p->color_trc)}}}});
    } else if (p->codec_type==AVMEDIA_TYPE_AUDIO) {
      result.insert({{"sample_rate",p->sample_rate},{"channels",p->ch_layout.nb_channels},
          {"initial_padding",p->initial_padding},{"trailing_padding",p->trailing_padding}});
    }
    info.streams.emplace_back(std::move(result));
  }
  return info;
}

std::vector<FrameStamp> scan_video(const std::filesystem::path &path,int index) {
  return scan_video(path,index,0);
}
std::vector<FrameStamp> scan_video(const std::filesystem::path &path,int index,std::size_t limit) {
  std::vector<FrameStamp> frames;
  Rational stream_end;
  decode(path,index,std::nullopt,[&](const AVFrame &frame,const AVStream &stream) {
    if (limit && frames.size()>=limit)
      throw Error("media_error","/video/duration","decoded frame count exceeds the verification limit");
    if (stream.codecpar->codec_type!=AVMEDIA_TYPE_VIDEO)
      throw Error("invalid_request","/video_stream","selected stream is not video");
    if (frame.pts==AV_NOPTS_VALUE)
      throw Error("unavailable_capability","/video_stream","exact editing requires original presentation timestamps");
    FrameStamp stamp;
    stamp.index=frames.size(); stamp.pts=frame.pts; stamp.duration=frame.duration;
    stamp.key_frame=frame.flags&AV_FRAME_FLAG_KEY;
    stamp.time_base=Rational(stream.time_base.num,stream.time_base.den);
    stamp.begin=Rational(stamp.pts)*stamp.time_base;
    if (!frames.empty() && !(frames.back().begin<stamp.begin))
      throw Error("unavailable_capability","/video_stream","presentation timestamps must strictly increase");
    frames.push_back(stamp);
    if (stream.duration!=AV_NOPTS_VALUE && stream.start_time!=AV_NOPTS_VALUE)
      stream_end=(Rational(stream.start_time)+Rational(stream.duration))*stamp.time_base;
    return false;
  });
  for (std::size_t i=0;i<frames.size();++i) {
    auto &f=frames[i];
    if (i+1<frames.size()) f.end=frames[i+1].begin;
    else if (f.duration>0) f.end=f.begin+Rational(f.duration)*f.time_base;
    else f.end=stream_end;
    if (!(f.begin<f.end)) throw Error("unavailable_capability","/video_stream","last displayed frame has no known positive duration");
  }
  return frames;
}

std::string digest_bytes(const std::uint8_t *bytes,std::size_t count) {
  std::unique_ptr<AVSHA,decltype(&av_free)> sha(av_sha_alloc(),av_free);
  if (!sha || av_sha_init(sha.get(),256)<0) throw std::bad_alloc();
  av_sha_update(sha.get(),bytes,count);
  std::array<unsigned char,32> digest;
  av_sha_final(sha.get(),digest.data());
  std::ostringstream result;
  for (auto v:digest) result<<std::hex<<std::setw(2)<<std::setfill('0')<<int(v);
  return result.str();
}
std::string digest_file(const std::filesystem::path &path) { return hash(path); }
std::string digest_pcm(const float *samples,std::size_t count) {
  std::vector<std::uint8_t> bytes(count*4);
  for (std::size_t i=0;i<count;++i) {
    auto bits=std::bit_cast<std::uint32_t>(samples[i]);
    for (unsigned j=0;j<4;++j) bytes[4*i+j]=std::uint8_t(bits>>(j*8));
  }
  return digest_bytes(bytes.data(),bytes.size());
}

VideoPicture read_picture(const std::filesystem::path &path,int stream,
                          const std::vector<FrameStamp> &frames,std::int64_t index,bool linear) {
  return read_picture(path,stream,frames,index,linear,{});
}
VideoPicture read_picture(const std::filesystem::path &path,int stream,
                          const std::vector<FrameStamp> &frames,std::int64_t index,bool linear,
                          const std::function<bool()> &cancelled) {
  return read_picture(path,stream,frames,index,linear,cancelled,false);
}
VideoPicture read_picture(const std::filesystem::path &path,int stream,
                          const std::vector<FrameStamp> &frames,std::int64_t index,bool linear,
                          const std::function<bool()> &cancelled,bool delivery_color) {
  if (index<0 || std::uint64_t(index)>=frames.size())
    throw Error("invalid_request","/frame","source frame is outside decoded source");
  // Start one random-access point before the latest one. Container seek indexes
  // can be in DTS, and B pictures displayed before a key picture may need its
  // preceding GOP. Decoder output is matched against the linear PTS index.
  std::int64_t key=0,previous=0;
  for (std::int64_t i=0;i<=index;++i) if (frames[i].key_frame) { previous=key; key=i; }
  VideoPicture picture;
  picture.seek_pts=frames[previous].pts;
  bool found=false;
  decode(path,stream,linear ? std::nullopt : std::optional<std::int64_t>(picture.seek_pts),[&](const AVFrame &frame,const AVStream &info) {
    if (!picture.decoded_count) picture.first_decoded_pts=frame.pts;
    ++picture.decoded_count;
    if (frame.pts!=frames[index].pts) return false;
    fill_picture(picture,frame,delivery_color ? PictureColor::delivery : PictureColor::legacy,info.codecpar);
    found=true; return true;
  },cancelled);
  if (!found) throw Error("media_error","/frame","seek/drain did not reproduce the indexed presentation frame");
  return picture;
}
static void read_pictures(const std::filesystem::path &path,int stream,const std::vector<FrameStamp> &frames,
                          PictureColor color,const char *field,
                          const std::function<void(const FrameStamp &,const VideoPicture &)> &consume) {
  std::size_t next=0;
  decode(path,stream,std::nullopt,[&](const AVFrame &frame,const AVStream &info) {
    if(next>=frames.size() || frames[next].index!=std::int64_t(next) || frame.pts!=frames[next].pts ||
        !(Rational(info.time_base.num,info.time_base.den)==frames[next].time_base))
      throw Error("media_error",field,"linear decode did not reproduce the indexed presentation clock");
    VideoPicture picture;fill_picture(picture,frame,color,color==PictureColor::delivery ? info.codecpar : nullptr);
    picture.first_decoded_pts=frames.front().pts;picture.decoded_count=next+1;
    consume(frames[next],picture);++next;return false;
  });
  if(next!=frames.size()) throw Error("media_error",field,"linear decode ended before the indexed pictures");
}
void read_measurement_pictures(const std::filesystem::path &path,int stream,const std::vector<FrameStamp> &frames,
                              const std::function<void(const FrameStamp &,const VideoPicture &)> &consume) {
  read_pictures(path,stream,frames,PictureColor::measurement,"/boundaries/video",consume);
}
void read_delivery_pictures(const std::filesystem::path &path,int stream,const std::vector<FrameStamp> &frames,
                            bool webm,const std::function<void(const FrameStamp &,const VideoPicture &)> &consume) {
  read_pictures(path,stream,frames,webm ? PictureColor::delivery : PictureColor::legacy,"/video",consume);
}

AudioData read_audio(const std::filesystem::path &path,int stream,Rational begin,Rational finish) {
  return read_audio(path,stream,begin,finish,0);
}
AudioData read_audio(const std::filesystem::path &path,int stream,Rational begin,Rational finish,std::int64_t sample_limit) {
  AudioData audio;
  bool timed=false;
  Rational next;
  std::int64_t decoded_samples=0;
  decode(path,stream,std::nullopt,[&](const AVFrame &frame,const AVStream &info) {
    decoded_samples+=frame.nb_samples;
    if (sample_limit && decoded_samples>sample_limit)
      throw Error("media_error","/audio/duration","decoded audio exceeds the verification sample limit");
    if (info.codecpar->codec_type!=AVMEDIA_TYPE_AUDIO || frame.sample_rate<=0 ||
        !av_channel_layout_check(&frame.ch_layout))
      throw Error("unavailable_capability","/audio_stream","unsupported audio sample clock/layout");
    if (frame.pts==AV_NOPTS_VALUE)
      throw Error("unavailable_capability","/audio_stream","exact audio requires presentation timestamps");
    const Rational base(info.time_base.num,info.time_base.den), step(1,frame.sample_rate);
    Rational raw=Rational(frame.pts)*base;
    // Reconstruct the continuous sample grid when a container rounds packet
    // PTS to coarse ticks; jumps larger than one tick retain their true gaps.
    if (timed && step<base && !(base<raw-next) && !(base<next-raw)) raw=next;
    if (timed && raw<next)
      throw Error("unavailable_capability","/audio_stream","overlapping audio sample intervals cannot be resolved exactly");
    next=raw+Rational(frame.nb_samples)*step; timed=true;
    int skip=0,discard=0;
    if (const auto *side=av_frame_get_side_data(&frame,AV_FRAME_DATA_SKIP_SAMPLES)) {
      if (side->size<10) throw Error("media_error","/audio_stream","malformed codec skip metadata");
      auto leading=AV_RL32(side->data),trailing=AV_RL32(side->data+4);
      if (leading>unsigned(frame.nb_samples) || trailing>unsigned(frame.nb_samples)-leading)
        throw Error("unavailable_capability","/audio_stream","codec discard exceeds decoded audio block");
      skip=int(leading); discard=int(trailing);
    }
    audio.leading_discard+=skip; audio.trailing_discard+=discard;
    auto block_begin=raw+Rational(skip)*step;
    auto block_end=raw+Rational(frame.nb_samples-discard)*step;
    if (!(block_begin<block_end)) return false;
    if (!audio.has_samples) { audio.origin=block_begin; audio.has_samples=true; }
    audio.end=block_end;
    int first=int(std::clamp<std::int64_t>(ceiling((begin-raw)*Rational(frame.sample_rate)),skip,frame.nb_samples-discard));
    int end=int(std::clamp<std::int64_t>(ceiling((finish-raw)*Rational(frame.sample_rate)),first,frame.nb_samples-discard));
    if (first==end) return false;
    AVChannelLayout layout{};
    if (av_channel_layout_copy(&layout,&frame.ch_layout)<0) throw std::bad_alloc();
    if (layout.order==AV_CHANNEL_ORDER_UNSPEC) av_channel_layout_default(&layout,layout.nb_channels);
    SwrContext *converter=nullptr;
    int status=swr_alloc_set_opts2(&converter,&layout,AV_SAMPLE_FMT_FLT,frame.sample_rate,
        &layout,static_cast<AVSampleFormat>(frame.format),frame.sample_rate,0,nullptr);
    Resampler resampler(converter); av_channel_layout_uninit(&layout);
    if (status<0) fail("configure source PCM conversion",status);
    if ((status=swr_init(resampler.get()))<0) fail("initialize source PCM conversion",status);
    AudioBlock block;
    block.pts=frame.pts; block.time_base=base; block.sample_rate=frame.sample_rate;
    block.channels=frame.ch_layout.nb_channels; block.offset=first; block.begin=raw+Rational(first)*step;
    std::vector<float> converted(std::size_t(frame.nb_samples)*block.channels);
    std::uint8_t *output[]={reinterpret_cast<std::uint8_t *>(converted.data())};
    int produced=swr_convert(resampler.get(),output,frame.nb_samples,
        const_cast<const std::uint8_t **>(frame.extended_data),frame.nb_samples);
    if (produced<0) fail("convert source PCM",produced);
    if (produced!=frame.nb_samples) throw Error("media_error","/audio_stream","source-rate PCM conversion unexpectedly delayed samples");
    if (std::any_of(converted.begin(),converted.end(),[](float sample){ return !std::isfinite(sample); }))
      throw Error("media_error","/audio_stream","source PCM contains a nonfinite sample");
    block.samples.assign(converted.begin()+std::size_t(first)*block.channels,
                         converted.begin()+std::size_t(end)*block.channels);
    audio.blocks.push_back(std::move(block));
    return false;
  });
  return audio;
}

Json probe(const std::filesystem::path &path,int stream,std::int64_t first,std::int64_t end) {
  auto info=inspect(path);
  Json::Object result{{"ok",true},{"version",1},
      {"asset",Json::Object{{"id","sha256:"+info.digest},{"path",info.path.string()},{"sha256",info.digest}}},
      {"streams",info.streams}};
  if (first>=0) {
    if (stream<0) stream=info.first_video;
    auto frames=scan_video(path,stream);
    if (end<=first || std::uint64_t(end)>frames.size())
      throw Error("invalid_request","/frames","expected a nonempty half-open range within decoded pictures");
    Json::Array selected;
    for (auto i=first;i<end;++i) selected.push_back(frames[i].json());
    result["frame_range"]=Json::Object{{"video_stream",stream},{"start",first},{"end",end},{"frames",std::move(selected)}};
  }
  return result;
}
}
