#include "media.h"
#include "preview_index.h"
#include "review_inputs.h"
#include "play_profile.h"
#include "play_progress.h"
#include <config.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#ifdef FREEJ_HAVE_LIBRESSL
#include <openssl/sha.h>
#endif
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
  PlayProgress::Phase progress("probing media",path);
  auto *profile=PlayProfile::active;
  PlayTimer timer(profile ? &profile->probe_ms : nullptr);
  std::error_code ec;
  if (!std::filesystem::is_regular_file(path,ec))
    throw Error("invalid_request","/file","expected a readable local regular file");
  AVFormatContext *raw=avformat_alloc_context();
  if (!raw) throw std::bad_alloc();
  raw->interrupt_callback.callback=[](void *opaque) noexcept -> int {
    try {
      const auto *stop=static_cast<const std::function<bool()> *>(opaque);
      return preview_interrupted() || (stop && *stop && (*stop)());
    } catch (...) { return 1; }
  };
  raw->interrupt_callback.opaque=const_cast<std::function<bool()> *>(cancelled);
  AVDictionary *options=nullptr;
  av_dict_set(&options,"protocol_whitelist","file",0);
  if (path.parent_path()=="/proc/self/fd") {
    // A watched demuxer can read the pinned asset only. Playlists or reference
    // media that open additional files cannot prove those bytes were watched.
    raw->io_open=[](AVFormatContext *ctx,AVIOContext **io,const char *url,int flags,AVDictionary **opts) {
      if (!ctx->url || std::strcmp(ctx->url,url)!=0) return AVERROR(EACCES);
      return avio_open2(io,url,flags,&ctx->interrupt_callback,opts);
    };
  }
  int status=avformat_open_input(&raw,path.c_str(),nullptr,&options);
  av_dict_free(&options);
  if (status<0) fail("open media",status);
  Input input(raw);
  status=avformat_find_stream_info(input.get(),nullptr);
  if (status<0) fail("inspect streams",status);
  return input;
}
class Sha256 {
public:
  Sha256() {
#ifdef FREEJ_HAVE_LIBRESSL
    require(SHA256_Init(&context_));
#else
    if (!context_ || av_sha_init(context_.get(),256)<0) throw std::bad_alloc();
#endif
  }
  void update(const std::uint8_t *bytes,std::size_t count) {
#ifdef FREEJ_HAVE_LIBRESSL
    require(SHA256_Update(&context_,bytes,count));
#else
    av_sha_update(context_.get(),bytes,count);
#endif
  }
  std::string finish() {
    std::array<unsigned char,32> digest;
#ifdef FREEJ_HAVE_LIBRESSL
    require(SHA256_Final(digest.data(),&context_));
#else
    av_sha_final(context_.get(),digest.data());
#endif
    constexpr char hex[]="0123456789abcdef";
    std::string result(2*digest.size(),'0');
    for (std::size_t i=0;i<digest.size();++i) {
      result[2*i]=hex[digest[i]>>4];
      result[2*i+1]=hex[digest[i]&15];
    }
    return result;
  }
private:
#ifdef FREEJ_HAVE_LIBRESSL
  SHA256_CTX context_;
  static void require(int ok) {
    if (!ok) throw Error("media_error","/file","could not compute SHA-256");
  }
#else
  std::unique_ptr<AVSHA,decltype(&av_free)> context_{av_sha_alloc(),av_free};
#endif
};

std::string hash(const std::filesystem::path &path) {
  PlayProgress::Phase progress("hashing source",path);
  auto *profile=PlayProfile::active;
  PlayTimer timer(profile ? &profile->hash_ms : nullptr);
  Sha256 sha;
  // Measure this opened stream, rather than a separate pathname stat. A source
  // that changes length is reported as counts once the total is contradicted.
  std::ifstream in(path,std::ios::binary|std::ios::ate);
  const auto size=in.tellg();
  progress.work("bytes",size>=0 ? std::optional<std::uint64_t>(size) : std::nullopt);
  in.seekg(0);
  std::uint64_t processed=0;
  std::array<unsigned char,65536> bytes;
  while (in) {
    check_preview_interrupt();
    in.read(reinterpret_cast<char *>(bytes.data()),bytes.size());
    sha.update(bytes.data(),in.gcount());
    if (profile) profile->hash_bytes+=in.gcount();
    processed+=in.gcount();
    progress.update(processed);
  }
  if (!in.eof()) throw Error("media_error","/file","could not read complete source identity");
  return sha.finish();
}
Json ticks(std::int64_t value) { return value==AV_NOPTS_VALUE ? Json() : Json(value); }

struct Decoder {
  std::function<bool()> cancelled;
  Input input;
  AVStream *stream;
  Codec codec;
  Packet packet{av_packet_alloc()};
  Frame frame{av_frame_alloc()};
  Decoder(const std::filesystem::path &path,int index,const std::function<bool()> &stop):
      cancelled(stop),input(open(path,&cancelled)) {
    if (index<0 || unsigned(index)>=input->nb_streams)
      throw Error("invalid_request","/stream","stream index is outside the source");
    stream=input->streams[index];
    const auto *decoder=avcodec_find_decoder(stream->codecpar->codec_id);
    if (!decoder) throw Error("unavailable_capability","/stream","selected decoder is unavailable");
    codec.reset(avcodec_alloc_context3(decoder));
    if (!codec || !packet || !frame) throw std::bad_alloc();
    int status=avcodec_parameters_to_context(codec.get(),stream->codecpar);
    if (status<0) fail("copy decoder parameters",status);
    codec->pkt_timebase=stream->time_base;
    if (stream->codecpar->codec_type==AVMEDIA_TYPE_AUDIO) codec->flags2|=AV_CODEC_FLAG2_SKIP_MANUAL;
    if ((status=avcodec_open2(codec.get(),decoder,nullptr))<0) fail("open decoder",status);
  }
  void seek(std::int64_t pts) {
    PlayProgress::Phase progress("seeking media");
    int status=av_seek_frame(input.get(),stream->index,pts,AVSEEK_FLAG_BACKWARD);
    if (status<0) fail("seek earlier decode point",status);
    avcodec_flush_buffers(codec.get());
  }
  // Receive before reading another packet, including delayed frames after drain.
  bool next() {
    for (;;) {
      if (preview_interrupted() || (cancelled && cancelled())) fail("decode media",AVERROR_EXIT);
      int status=avcodec_receive_frame(codec.get(),frame.get());
      if (status>=0) return true;
      if (status==AVERROR_EOF) return false;
      if (status!=AVERROR(EAGAIN)) fail("receive decoded frame",status);
      status=av_read_frame(input.get(),packet.get());
      if (status==AVERROR_EOF) status=avcodec_send_packet(codec.get(),nullptr);
      else if (status<0) fail("read media",status);
      else {
        status=packet->stream_index==stream->index ? avcodec_send_packet(codec.get(),packet.get()) : 0;
        av_packet_unref(packet.get());
      }
      if (status<0) fail("send media packet",status);
    }
  }
};

void decode(const std::filesystem::path &path,int index,std::optional<std::int64_t> seek,
            const std::function<bool(const AVFrame &,const AVStream &)> &consume,
            const std::function<bool()> &cancelled={}) {
  Decoder decoder(path,index,cancelled);
  if (seek) decoder.seek(*seek);
  while (decoder.next()) if (consume(*decoder.frame,*decoder.stream)) return;
}
enum class PictureColor { legacy, measurement, delivery };
void fill_picture(VideoPicture &picture,const AVFrame &frame,PictureColor color,const AVCodecParameters *stream=nullptr) {
  PlayProgress::Phase progress("converting picture");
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
  progress.work("rows",frame.height);
  int rows=sws_scale(scaler.get(),frame.data,frame.linesize,0,frame.height,output,strides);
  if (rows!=frame.height) throw Error("media_error","/frame","pixel conversion did not produce a complete picture");
  progress.update(rows);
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
const std::filesystem::path &MediaInfo::input_path() const {
  return review_input ? review_input->opened_path() : path;
}

MediaInfo inspect(const std::filesystem::path &path,Json *format_metadata,MediaVerification verification) {
  MediaInfo info;
  info.path=std::filesystem::canonical(path);
  std::shared_ptr<ReviewInput> watched;
  if (verification!=MediaVerification::direct) watched=std::make_shared<ReviewInput>(path);
  auto input=open(watched ? watched->opened_path() : path);
  if (verification==MediaVerification::preview || verification==MediaVerification::progressive)
    info.digest=watched->preview_digest(info.path,input->duration);
  else info.digest=watched ? watched->digest() : hash(path);
  info.review_input=std::move(watched);
  const auto tag=[&](const char *key) -> Json {
    const auto *entry=av_dict_get(input->metadata,key,nullptr,0);
    return entry ? Json(entry->value) : Json();
  };
  if (format_metadata) *format_metadata=Json::Object{{"format",input->iformat->name},
      {"duration",input->duration==AV_NOPTS_VALUE ? Json() : Rational(input->duration,AV_TIME_BASE).json()},
      {"preset",tag("FREEJ_DELIVERY_PRESET")},{"identity_sha256",tag("FREEJ_DELIVERY_IDENTITY")},
      {"identity_version",tag("FREEJ_DELIVERY_IDENTITY_VERSION")},{"view",tag("FREEJ_DELIVERY_VIEW")}};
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

struct VideoIndexScan::State {
  Decoder decoder;
  std::optional<FrameStamp> pending;
  bool ended=false;
  State(const std::filesystem::path &path,int stream,const std::function<bool()> &cancelled)
      :decoder(path,stream,cancelled) {}

  std::optional<FrameStamp> next_stamp() {
    if (!decoder.next()) return std::nullopt;
    const auto &frame=*decoder.frame;
    const auto &stream=*decoder.stream;
    if (stream.codecpar->codec_type!=AVMEDIA_TYPE_VIDEO)
      throw Error("media_error","/video_stream","selected stream is not video");
    if (frame.pts==AV_NOPTS_VALUE)
      throw Error("unavailable_capability","/video_stream","exact editing requires original presentation timestamps");
    FrameStamp stamp;
    stamp.pts=frame.pts;
    stamp.duration=frame.duration;
    stamp.key_frame=frame.flags&AV_FRAME_FLAG_KEY;
    stamp.time_base=Rational(stream.time_base.num,stream.time_base.den);
    stamp.begin=Rational(stamp.pts)*stamp.time_base;
    return stamp;
  }
};

VideoIndexScan::VideoIndexScan(const std::filesystem::path &path,int stream,const std::function<bool()> &cancelled)
    :state_(std::make_unique<State>(path,stream,cancelled)) {}
VideoIndexScan::~VideoIndexScan()=default;
void VideoIndexScan::seek(std::int64_t pts) {
  state_->decoder.seek(pts);
  state_->pending.reset();
  state_->ended=false;
}
bool VideoIndexScan::next(FrameStamp &stamp) {
  auto &s=*state_;
  if (s.ended) return false;
  if (!s.pending) s.pending=s.next_stamp();
  if (!s.pending) { s.ended=true; return false; }
  // Keep the previous frame until the decoder has provided its exact end.
  auto next=s.next_stamp();
  stamp=*s.pending;
  s.pending=next;
  if (next) stamp.end=next->begin;
  else {
    s.ended=true;
    const auto &stream=*s.decoder.stream;
    if (stamp.duration>0) stamp.end=stamp.begin+Rational(stamp.duration)*stamp.time_base;
    else if (stream.duration!=AV_NOPTS_VALUE && stream.start_time!=AV_NOPTS_VALUE)
      stamp.end=(Rational(stream.start_time)+Rational(stream.duration))*stamp.time_base;
  }
  if (!(stamp.begin<stamp.end))
    throw Error("unavailable_capability","/video_stream",next ?
        "presentation timestamps must strictly increase" : "last displayed frame has no known positive duration");
  return true;
}

std::vector<FrameStamp> scan_video(const std::filesystem::path &path,int index) {
  return scan_video(path,index,0);
}
std::vector<FrameStamp> scan_video(const std::filesystem::path &path,int index,std::size_t limit) {
  PlayProgress::Phase progress("building video index",path,index);
  progress.work("frames",std::nullopt);
  auto *profile=PlayProfile::active;
  PlayTimer timer(profile ? &profile->index_ms : nullptr);
  std::vector<FrameStamp> frames;
  std::size_t previous_key=0,last_key=0;
  VideoIndexScan scan(path,index,{});
  FrameStamp stamp;
  while (scan.next(stamp)) {
    if (limit && frames.size()>=limit)
      throw Error("media_error","/video/duration","decoded frame count exceeds the verification limit");
    stamp.index=frames.size();
    if (stamp.key_frame) { previous_key=last_key; last_key=frames.size(); }
    stamp.seek_pts=frames.empty() ? stamp.pts : frames[previous_key].pts;
    frames.push_back(stamp);
    if (profile) ++profile->index_frames;
    progress.update(frames.size(),static_cast<double>(stamp.begin.num)/stamp.begin.den);
  }
  return frames;
}

namespace {
bool mp4_table_boxes(std::ifstream &input,std::uint64_t begin,std::uint64_t end,unsigned depth,
    std::size_t &boxes,bool &movie,const std::function<bool()> &cancelled) {
  if (depth>6) return false;
  for (auto offset=begin;offset<end;) {
    if (++boxes>100000 || end-offset<8) return false;
    if (cancelled && cancelled()) fail("index video",AVERROR_EXIT);
    std::array<std::uint8_t,16> header{};
    input.seekg(static_cast<std::streamoff>(offset));
    if (!input.read(reinterpret_cast<char *>(header.data()),8)) return false;
    auto size=std::uint64_t(AV_RB32(header.data()));
    const std::string_view type(reinterpret_cast<const char *>(header.data()+4),4);
    auto header_size=8u;
    if (size==1) {
      if (end-offset<16 || !input.read(reinterpret_cast<char *>(header.data()+8),8)) return false;
      size=AV_RB64(header.data()+8);
      header_size=16;
    } else if (size==0) size=end-offset;
    if (size<header_size || size>end-offset) return false;

    // The demuxer's seek entries carry decode timestamps. Composition
    // offsets, fragmented tables and timeline edits can change display
    // timestamps independently of codec reordering.
    if (type=="ctts" || type=="cslg" || type=="moof" || type=="mvex") return false;
    if (type=="elst") {
      std::array<std::uint8_t,28> edit{};
      const auto length=size-header_size;
      if ((length!=20 && length!=28) || !input.read(reinterpret_cast<char *>(edit.data()),length)) return false;
      if (AV_RB32(edit.data())!=(length==28 ? 0x01000000u : 0u) || AV_RB32(edit.data()+4)!=1) return false;
      const auto origin=length==28 ? AV_RB64(edit.data()+16) : AV_RB32(edit.data()+12);
      if (origin || AV_RB32(edit.data()+length-4)!=0x00010000u) return false;
    }
    if (type=="moov") {
      if (depth || movie) return false;
      movie=true;
    }
    if (type=="moov" || type=="trak" || type=="mdia" || type=="minf" || type=="stbl" || type=="edts") {
      if (!mp4_table_boxes(input,offset+header_size,offset+size,depth+1,boxes,movie,cancelled)) return false;
    }
    offset+=size;
  }
  return true;
}

bool mp4_has_direct_timestamps(const std::filesystem::path &path,const std::function<bool()> &cancelled) {
  std::ifstream input(path,std::ios::binary|std::ios::ate);
  const auto size=input.tellg();
  std::size_t boxes=0;
  bool movie=false;
  return size>0 && mp4_table_boxes(input,0,static_cast<std::uint64_t>(size),0,boxes,movie,cancelled) && movie;
}
}

std::vector<FrameStamp> mp4_video_index(const std::filesystem::path &path,int index,
    const std::function<bool()> &cancelled) {
  try {
    auto input=open(path,&cancelled);
    if (!std::string_view(input->iformat->name).starts_with("mov,") || index<0 ||
        unsigned(index)>=input->nb_streams) return {};
    auto *stream=input->streams[index];
    const auto &codec=*stream->codecpar;
    // Restrict table use to codecs and streams with one display sample per
    // indexed packet, no reorder, and independently decodable frames.
    const bool intra_codec=codec.codec_id==AV_CODEC_ID_H264 && codec.field_order==AV_FIELD_PROGRESSIVE;
    const auto count=avformat_index_get_entries_count(stream);
    if (!intra_codec || codec.video_delay || count<3 || count>2000000 ||
        stream->nb_frames!=count || stream->start_time==AV_NOPTS_VALUE ||
        stream->duration<=0 || stream->duration%count) return {};
    const Rational base(stream->time_base.num,stream->time_base.den);
    const auto rate=stream->avg_frame_rate;
    const auto duration=stream->duration/count;
    if (rate.num<=0 || rate.den<=0 || Rational(duration)*base!=Rational(rate.den,rate.num)) return {};
    if (!mp4_has_direct_timestamps(path,cancelled)) return {};

    std::vector<FrameStamp> frames;
    frames.reserve(count);
    for (int i=0;i<count;++i) {
      if (i%1024==0 && cancelled && cancelled()) fail("index video",AVERROR_EXIT);
      const auto *entry=avformat_index_get_entry(stream,i);
      if (!entry || entry->flags!=AVINDEX_KEYFRAME || entry->size<=0 || entry->pos<0 ||
          Wide(stream->start_time)+Wide(i)*duration!=entry->timestamp) return {};
      const auto pts=entry->timestamp;
      const auto begin=Rational(pts)*base;
      frames.push_back({i,pts,duration,base,begin,begin+Rational(duration)*base,true,
          i ? frames.back().pts : pts});
    }

    // Check decoded presentation and duration at separated table positions.
    // If even one disagrees, the exact decoder scan provides the index.
    for (const int sample:{0,count/2,count-1}) {
      VideoIndexScan scan(path,index,cancelled);
      if (sample) scan.seek(frames[sample].pts);
      FrameStamp stamp;
      const auto &expected=frames[sample];
      if (!scan.next(stamp) || stamp.pts!=expected.pts || stamp.duration!=expected.duration ||
          stamp.time_base!=base || stamp.end!=expected.end || !stamp.key_frame) return {};
    }
    return frames;
  } catch (const Error &error) {
    if (error.code=="interrupted") throw;
    return {};
  }
}

std::string digest_bytes(const std::uint8_t *bytes,std::size_t count) {
  Sha256 sha;
  sha.update(bytes,count);
  return sha.finish();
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
  PlayProgress::Phase progress("decoding picture",path,stream);
  progress.work("frames",std::nullopt);
  auto *profile=PlayProfile::active;
  PlayTimer timer(profile ? &profile->picture_ms : nullptr);
  if (index<0 || std::uint64_t(index)>=frames.size())
    throw Error("invalid_request","/frame","source frame is outside decoded source");
  // Start one random-access point before the latest one. Container seek indexes
  // can be in DTS, and B pictures displayed before a key picture may need its
  // preceding GOP. Decoder output is matched against the linear PTS index.
  VideoPicture picture;
  picture.seek_pts=frames[index].seek_pts;
  bool found=false;
  decode(path,stream,linear ? std::nullopt : std::optional<std::int64_t>(picture.seek_pts),[&](const AVFrame &frame,const AVStream &info) {
    if (!picture.decoded_count) picture.first_decoded_pts=frame.pts;
    ++picture.decoded_count;
    progress.update(picture.decoded_count,double(frame.pts)*info.time_base.num/info.time_base.den);
    if (profile) ++profile->picture_frames;
    if (frame.pts!=frames[index].pts) return false;
    fill_picture(picture,frame,delivery_color ? PictureColor::delivery : PictureColor::legacy,info.codecpar);
    found=true; return true;
  },cancelled);
  if (!found) throw Error("media_error","/frame","seek/drain did not reproduce the indexed presentation frame");
  return picture;
}
struct PictureReader::State {
  std::filesystem::path path;
  int stream;
  std::unique_ptr<Decoder> decoder;
  std::int64_t next=-1;
};
PictureReader::PictureReader(const std::filesystem::path &path,int stream):state_(new State{path,stream,{}}) {}
PictureReader::~PictureReader()=default;
VideoPicture PictureReader::read(const std::vector<FrameStamp> &frames,std::int64_t index,
                                 const std::function<bool()> &cancelled,bool delivery_color) {
  auto &s=*state_;
  PlayProgress::Phase progress("decoding picture",s.path,s.stream);
  progress.work("frames",std::nullopt);
  std::uint64_t decoded=0;
  auto *profile=PlayProfile::active;
  PlayTimer timer(profile ? &profile->picture_ms : nullptr);
  const auto &target=frames.at(index);
  VideoPicture picture;
  try {
    if (!s.decoder) s.decoder=std::make_unique<Decoder>(s.path,s.stream,cancelled);
    s.decoder->cancelled=cancelled;
    if (s.next!=index) {
      PlayProgress::Phase seeking("seeking picture",s.path,s.stream);
      s.decoder->seek(target.seek_pts);
    }
    while (s.decoder->next()) {
      const auto &frame=*s.decoder->frame;
      if (profile) ++profile->picture_frames;
      const auto base=s.decoder->stream->time_base;
      progress.update(++decoded,double(frame.pts)*base.num/base.den);
      if (frame.pts!=target.pts) continue;
      fill_picture(picture,frame,delivery_color ? PictureColor::delivery : PictureColor::legacy,s.decoder->stream->codecpar);
      s.next=index+1;
      s.decoder->cancelled={};
      return picture;
    }
    throw Error("media_error","/frame","decoder did not reproduce the indexed presentation frame");
  } catch (...) {
    s.decoder.reset(); s.next=-1;
    throw;
  }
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

void stream_delivery_pictures(const std::filesystem::path &path,int index,bool webm,std::int64_t limit,
                            const std::function<void(const FrameStamp &,const VideoPicture &)> &consume) {
  Decoder decoder(path,index,{});
  std::optional<FrameStamp> previous;
  VideoPicture picture;
  std::int64_t count=0;
  while (decoder.next()) {
    const auto &frame=*decoder.frame;
    const auto &stream=*decoder.stream;
    if (count>=limit) throw Error("media_error","/video/duration","decoded frame count exceeds the verification limit");
    if (stream.codecpar->codec_type!=AVMEDIA_TYPE_VIDEO || frame.pts==AV_NOPTS_VALUE)
      throw Error("unavailable_capability","/video_stream","exact verification requires video presentation timestamps");
    FrameStamp stamp;
    stamp.index=count++; stamp.pts=frame.pts; stamp.duration=frame.duration;
    stamp.time_base=Rational(stream.time_base.num,stream.time_base.den);
    stamp.begin=Rational(stamp.pts)*stamp.time_base;
    stamp.key_frame=frame.flags&AV_FRAME_FLAG_KEY;
    if (previous) {
      if (!(previous->begin<stamp.begin))
        throw Error("unavailable_capability","/video_stream","presentation timestamps must strictly increase");
      previous->end=stamp.begin;
      consume(*previous,picture);
    }
    // Retain one converted picture until the next timestamp supplies its end.
    if (frame.width<=0 || frame.height<=0 || frame.width>4096 || frame.height>4096)
      throw Error("unavailable_capability","/video/dimensions","verification raster exceeds 4096 pixels per side");
    fill_picture(picture,frame,webm ? PictureColor::delivery : PictureColor::legacy,webm ? stream.codecpar : nullptr);
    previous=stamp;
  }
  if (previous) {
    const auto &stream=*decoder.stream;
    previous->end=previous->duration>0 ? previous->begin+Rational(previous->duration)*previous->time_base :
        stream.duration!=AV_NOPTS_VALUE && stream.start_time!=AV_NOPTS_VALUE ?
        (Rational(stream.start_time)+Rational(stream.duration))*previous->time_base : Rational();
    if (!(previous->begin<previous->end))
      throw Error("unavailable_capability","/video_stream","last displayed frame has no known positive duration");
    consume(*previous,picture);
  }
}

AudioData read_audio(const std::filesystem::path &path,int stream,Rational begin,Rational finish) {
  return read_audio(path,stream,begin,finish,0);
}
static std::vector<float> convert_audio_frame(const AVFrame &frame) {
  AVChannelLayout layout{};
  if (av_channel_layout_copy(&layout,&frame.ch_layout)<0) throw std::bad_alloc();
  if (layout.order==AV_CHANNEL_ORDER_UNSPEC) av_channel_layout_default(&layout,layout.nb_channels);
  SwrContext *converter=nullptr;
  int status=swr_alloc_set_opts2(&converter,&layout,AV_SAMPLE_FMT_FLT,frame.sample_rate,
      &layout,static_cast<AVSampleFormat>(frame.format),frame.sample_rate,0,nullptr);
  Resampler resampler(converter); av_channel_layout_uninit(&layout);
  if (status<0) fail("configure source PCM conversion",status);
  if ((status=swr_init(resampler.get()))<0) fail("initialize source PCM conversion",status);
  std::vector<float> converted(std::size_t(frame.nb_samples)*frame.ch_layout.nb_channels);
  std::uint8_t *output[]={reinterpret_cast<std::uint8_t *>(converted.data())};
  int produced=swr_convert(resampler.get(),output,frame.nb_samples,
      const_cast<const std::uint8_t **>(frame.extended_data),frame.nb_samples);
  if (produced<0) fail("convert source PCM",produced);
  if (produced!=frame.nb_samples) throw Error("media_error","/audio_stream","source-rate PCM conversion unexpectedly delayed samples");
  if (std::any_of(converted.begin(),converted.end(),[](float sample){ return !std::isfinite(sample); }))
    throw Error("media_error","/audio_stream","source PCM contains a nonfinite sample");
  if (auto *profile=PlayProfile::active)
    profile->decode_block_peak_bytes=std::max<std::uint64_t>(profile->decode_block_peak_bytes,converted.size()*sizeof(float));
  return converted;
}

struct AudioStreamReader::State {
  std::filesystem::path path;
  int stream;
  PlayProgress::Phase opening;
  Decoder decoder;
  AudioData audio;
  bool timed=false;
  Rational next;
  std::int64_t decoded_samples=0;
  std::int64_t sample_limit;
  AudioIndex *build;
  std::optional<std::int64_t> indexed_pts;
  std::optional<std::pair<Rational,Rational>> range;
  State(const std::filesystem::path &path,int stream,std::int64_t limit,AudioIndex *index,
        std::optional<std::pair<Rational,Rational>> selected,const std::function<void()> &checkpoint)
      :path(path),stream(stream),opening("preparing source audio",path,stream),
        decoder(path,stream,[checkpoint] { if (checkpoint) checkpoint(); return false; }),sample_limit(limit),build(index),range(selected) {
    // Priming, discard metadata, gaps and trim ranges make duration-derived
    // decoded-sample totals unreliable. Count consumed decoder samples.
    opening.finish();
    decoder.cancelled={}; // The constructor's borrowed preparation ends here.
  }
  bool read(AudioBlock &block,std::optional<std::size_t> index_limit={}) {
    PlayProgress::Phase progress("preparing source audio",path,stream);
    progress.work("decoded samples",std::nullopt); progress.baseline(decoded_samples);
    auto *profile=PlayProfile::active;
    for (;;) {
    if (index_limit && build->frames.size()==*index_limit) return true;
    if (!decoder.next()) return false;
    const auto &frame=*decoder.frame;
    const auto &info=*decoder.stream;
    if (frame.nb_samples<0 || frame.nb_samples>std::numeric_limits<std::int64_t>::max()-decoded_samples)
      throw Error("unavailable_capability","/audio/duration","decoded sample count exceeds signed 64-bit bounds");
    decoded_samples+=frame.nb_samples;
    if (profile) profile->audio_samples+=frame.nb_samples;
    if (sample_limit && decoded_samples>sample_limit)
      throw Error("media_error","/audio/duration","decoded audio exceeds the verification sample limit");
    if (info.codecpar->codec_type!=AVMEDIA_TYPE_AUDIO || frame.sample_rate<=0 ||
        !av_channel_layout_check(&frame.ch_layout))
      throw Error("unavailable_capability","/audio_stream","unsupported audio sample clock/layout");
    if (std::uint64_t(frame.nb_samples)>64*1024*1024/sizeof(float)/frame.ch_layout.nb_channels)
      throw Error("unavailable_capability","/audio_stream","decoded audio block exceeds 64 MiB");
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
    progress.update(decoded_samples,static_cast<double>(next.num)/next.den);
    if (build) {
      if (!build->minimum_sample_rate || frame.sample_rate<build->minimum_sample_rate)
        build->minimum_sample_rate=frame.sample_rate;
    }
    if (build && build->independent) {
      // Only restart codecs with independent frames and no priming history.
      auto codec=info.codecpar->codec_id;
      constexpr AVCodecID independent[]={AV_CODEC_ID_FLAC,AV_CODEC_ID_PCM_U8,AV_CODEC_ID_PCM_S16LE,
          AV_CODEC_ID_PCM_S16BE,AV_CODEC_ID_PCM_S24LE,AV_CODEC_ID_PCM_S24BE,AV_CODEC_ID_PCM_S32LE,
          AV_CODEC_ID_PCM_S32BE,AV_CODEC_ID_PCM_F32LE,AV_CODEC_ID_PCM_F32BE,AV_CODEC_ID_PCM_F64LE,AV_CODEC_ID_PCM_F64BE};
      build->independent=std::find(std::begin(independent),std::end(independent),codec)!=std::end(independent) &&
          !av_frame_get_side_data(&frame,AV_FRAME_DATA_SKIP_SAMPLES) &&
          (!indexed_pts || *indexed_pts<frame.pts);
      indexed_pts=frame.pts;
    }
    int skip=0,discard=0;
    if (const auto *side=av_frame_get_side_data(&frame,AV_FRAME_DATA_SKIP_SAMPLES)) {
      if (side->size<10) throw Error("media_error","/audio_stream","malformed codec skip metadata");
      auto leading=AV_RL32(side->data),trailing=AV_RL32(side->data+4);
      if (leading>unsigned(frame.nb_samples) || trailing>unsigned(frame.nb_samples)-leading)
        throw Error("unavailable_capability","/audio_stream","codec discard exceeds decoded audio block");
      skip=int(leading); discard=int(trailing);
    }
    audio.leading_discard+=skip; audio.trailing_discard+=discard;
    if (build) build->frames.push_back({frame.pts,raw,frame.nb_samples,frame.sample_rate,skip,discard});
    auto block_begin=raw+Rational(skip)*step;
    auto block_end=raw+Rational(frame.nb_samples-discard)*step;
    if (!(block_begin<block_end)) continue;
    if (!audio.has_samples) { audio.origin=block_begin; audio.has_samples=true; }
    audio.end=block_end;
    int first=skip,end=frame.nb_samples-discard;
    if (range) {
      first=int(std::clamp<std::int64_t>(ceiling((range->first-raw)*Rational(frame.sample_rate)),skip,end));
      end=int(std::clamp<std::int64_t>(ceiling((range->second-raw)*Rational(frame.sample_rate)),first,end));
    }
    if (first==end) continue;
    auto converted=convert_audio_frame(frame);
    if (build) continue;
    block={};
    block.pts=frame.pts; block.time_base=base; block.sample_rate=frame.sample_rate;
    block.channels=frame.ch_layout.nb_channels; block.offset=first; block.begin=raw+Rational(first)*step;
    block.samples.assign(converted.begin()+std::size_t(first)*block.channels,
                         converted.begin()+std::size_t(end)*block.channels);
    return true;
    }
  }
};
AudioStreamReader::AudioStreamReader(const std::filesystem::path &path,int stream,std::int64_t limit,
                                   const std::function<void()> &checkpoint) try
    :state_(std::make_unique<State>(path,stream,limit,nullptr,std::nullopt,checkpoint)) {}
catch (...) { if (checkpoint) checkpoint(); throw; }
AudioStreamReader::AudioStreamReader(const std::filesystem::path &path,int stream,Rational begin,Rational end,
                                   std::int64_t limit,AudioIndex *index,const std::function<void()> &checkpoint) try
    :state_(std::make_unique<State>(path,stream,limit,index,std::make_pair(begin,end),checkpoint)) {}
catch (...) { if (checkpoint) checkpoint(); throw; }
AudioStreamReader::~AudioStreamReader()=default;
bool AudioStreamReader::next(AudioBlock &block,const std::function<void()> &checkpoint) {
  auto &cancelled=state_->decoder.cancelled;
  cancelled=[&] { if (checkpoint) checkpoint(); return false; };
  struct Clear { std::function<bool()> &callback; ~Clear() { callback={}; } } clear{cancelled};
  try { return state_->read(block); }
  catch (...) { if (checkpoint) checkpoint(); throw; }
}
bool AudioStreamReader::scan_index(std::size_t count,const std::function<void()> &checkpoint) {
  auto &s=*state_;
  auto &cancelled=s.decoder.cancelled;
  cancelled=[&] { if (checkpoint) checkpoint(); return false; };
  struct Clear { std::function<bool()> &callback; ~Clear() { callback={}; } } clear{cancelled};
  AudioBlock unused;
  try { return s.read(unused,s.build->frames.size()+count); }
  catch (...) { if (checkpoint) checkpoint(); throw; }
}
bool AudioStreamReader::seek_index(std::int64_t pts,int rate,const std::function<void()> &checkpoint) {
  auto &decoder=state_->decoder;
  const auto base=decoder.stream->time_base;
  // With coarse ticks, the rounded audio sample grid depends on the earlier
  // decoded history. Re-establish it by replaying from origin in that case.
  if (Rational(1,rate)<Rational(base.num,base.den)) return false;
  decoder.cancelled=[&] { if (checkpoint) checkpoint(); return false; };
  struct Clear { std::function<bool()> &callback; ~Clear() { callback={}; } } clear{decoder.cancelled};
  decoder.seek(pts);
  return true;
}
const AudioData &AudioStreamReader::summary() const { return state_->audio; }

static AudioData decode_audio(const std::filesystem::path &path,int stream,Rational begin,Rational finish,
                              std::int64_t sample_limit,AudioIndex *build) {
  auto *profile=PlayProfile::active;
  PlayTimer timer(profile ? &profile->audio_ms : nullptr);
  AudioStreamReader reader(path,stream,begin,finish,sample_limit,build);
  std::vector<AudioBlock> blocks;
  AudioBlock block;
  std::uint64_t retained_bytes=0;
  while (reader.next(block)) {
    blocks.push_back(std::move(block));
    if (profile) {
      auto bytes=blocks.back().samples.size()*sizeof(float);
      profile->pcm_bytes+=bytes;
      retained_bytes+=bytes;
      profile->source_window_peak_bytes=std::max(profile->source_window_peak_bytes,retained_bytes);
    }
  }
  auto audio=reader.summary();
  audio.blocks=std::move(blocks);
  return audio;
}

AudioData read_audio(const std::filesystem::path &path,int stream,Rational begin,Rational finish,std::int64_t sample_limit) {
  return decode_audio(path,stream,begin,finish,sample_limit,nullptr);
}
AudioData validate_audio(const std::filesystem::path &path,int stream,Rational begin,Rational end,AudioIndex &index) {
  return decode_audio(path,stream,begin,end,0,&index);
}

struct AudioRangeReader::State {
  std::filesystem::path path;
  int stream;
  const AudioIndex &index;
  std::unique_ptr<Decoder> decoder;
  // cache holds a contiguous suffix ending immediately before next.
  std::deque<AudioBlock> cache;
  std::size_t next=0;
  bool ready=false;
  std::vector<AudioBlock> read(Rational begin,Rational end,const std::function<void()> &checkpoint);

  bool advance() {
    if (!decoder->next()) return false;
    if (auto *profile=PlayProfile::active) profile->audio_samples+=decoder->frame->nb_samples;
    return true;
  }
  void open_at(std::size_t first,const std::function<bool()> &cancelled) {
    cache.clear(); next=0; ready=false;
    decoder=std::make_unique<Decoder>(path,stream,cancelled);
    if (!first || !index.independent) return;
    try {
      decoder->seek(index.frames[first].pts);
      if (advance()) {
        auto pts=decoder->frame->pts;
        auto it=std::lower_bound(index.frames.begin(),index.frames.end(),pts,
            [](const AudioSeekPoint &f,std::int64_t value){return f.pts<value;});
        if (it!=index.frames.end() && it->pts==pts && it->samples==decoder->frame->nb_samples &&
            it->rate==decoder->frame->sample_rate && std::size_t(it-index.frames.begin())<=first) {
          next=it-index.frames.begin(); ready=true; return;
        }
      }
    } catch (const Error &e) {
      if (e.code!="media_error") throw;
    }
    // Not all demuxers seek to the original decoder block boundary.
    decoder=std::make_unique<Decoder>(path,stream,cancelled);
  }
  const AVFrame &take(const std::function<void()> &checkpoint) {
    if (checkpoint) checkpoint();
    if (!ready && !advance()) throw Error("media_error","/audio","decoder ended before its validated sample clock");
    ready=false;
    const auto &f=*decoder->frame;
    const auto &stamp=index.frames.at(next++);
    if (stamp.pts!=f.pts || stamp.samples!=f.nb_samples || stamp.rate!=f.sample_rate)
      throw Error("media_error","/audio","decoder did not reproduce its validated sample clock");
    return f;
  }
};
AudioRangeReader::AudioRangeReader(const std::filesystem::path &path,int stream,const AudioIndex &index):
    state_(new State{path,stream,index,{},{}}) {}
AudioRangeReader::~AudioRangeReader()=default;
std::vector<AudioBlock> AudioRangeReader::read(Rational begin,Rational end,const std::function<void()> &checkpoint) {
  try {
    return state_->read(begin,end,checkpoint);
  } catch (...) {
    state_->decoder.reset();
    state_->cache.clear();
    if (checkpoint) checkpoint(); // Restore the caller's failure after an AV interrupt callback.
    throw;
  }
}
std::vector<AudioBlock> AudioRangeReader::State::read(Rational begin,Rational end,const std::function<void()> &checkpoint) {
  PlayProgress::Phase progress("reading source audio window",path,stream);
  progress.work("audio frames",std::nullopt);
  std::uint64_t consumed=0;
  auto *profile=PlayProfile::active;
  PlayTimer timer(profile ? &profile->audio_ms : nullptr);
  const auto &frames=index.frames;
  auto first=std::upper_bound(frames.begin(),frames.end(),begin,[](Rational t,const AudioSeekPoint &f) {
    return t<f.begin+Rational(f.samples,f.rate);
  });
  std::vector<AudioBlock> result;
  if (first==frames.end() || !(first->begin<end)) return result;
  auto position=std::size_t(first-frames.begin());
  const std::function<bool()> cancelled=[&] { if (checkpoint) checkpoint(); return false; };
  struct Clear { State &state; ~Clear() { if (state.decoder) state.decoder->cancelled={}; } } clear{*this};
  if (!decoder || position<next-cache.size() || (index.independent && position>next))
    open_at(position,cancelled);
  else decoder->cancelled=cancelled;
  while (!cache.empty() && next-cache.size()<position) cache.pop_front();
  while (next<position) { take(checkpoint); progress.update(++consumed); }
  std::uint64_t output_bytes=0,cache_bytes=0;
  if (profile) for (const auto &block:cache) cache_bytes+=block.samples.size()*sizeof(float);
  for (auto i=position;i<frames.size() && frames[i].begin<end;++i) {
    const auto &f=frames[i];
    if (i==next) {
      const auto &frame=take(checkpoint);
      progress.update(++consumed,double(f.begin.num)/f.begin.den);
      AudioBlock block;
      block.channels=frame.ch_layout.nb_channels;
      block.time_base=Rational(decoder->stream->time_base.num,decoder->stream->time_base.den);
      if (f.skip+f.discard<f.samples) block.samples=convert_audio_frame(frame);
      if (profile) cache_bytes+=block.samples.size()*sizeof(float);
      cache.push_back(std::move(block));
    }
    const auto &source=cache.at(i-(next-cache.size()));
    auto a=std::clamp(ceiling((begin-f.begin)*Rational(f.rate)),std::int64_t(f.skip),std::int64_t(f.samples-f.discard));
    auto z=std::clamp(ceiling((end-f.begin)*Rational(f.rate)),a,std::int64_t(f.samples-f.discard));
    if (a==z) continue;
    AudioBlock block;
    block.pts=f.pts; block.time_base=source.time_base; block.offset=a; block.begin=f.begin+Rational(a,f.rate);
    block.channels=source.channels; block.sample_rate=f.rate;
    block.samples.assign(source.samples.begin()+a*block.channels,source.samples.begin()+z*block.channels);
    if (profile) output_bytes+=block.samples.size()*sizeof(float);
    result.push_back(std::move(block));
  }
  // The next aligned mix block may request the same interpolation neighbours.
  // Keep the crossing codec frame(s), release the rest before returning.
  const auto keep=end-Rational(2,index.minimum_sample_rate);
  while (!cache.empty()) {
    const auto &front=frames[next-cache.size()];
    if (keep<front.begin+Rational(front.samples,front.rate)) break;
    cache.pop_front();
  }
  if (profile) {
    profile->pcm_bytes+=output_bytes;
    profile->source_window_peak_bytes=std::max(profile->source_window_peak_bytes,output_bytes);
    profile->reader_cache_peak_bytes=std::max(profile->reader_cache_peak_bytes,cache_bytes);
  }
  return result;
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
