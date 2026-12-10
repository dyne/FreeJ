#include "render.h"
#include "cue_bindings.h"
#include "play_progress.h"
#include "../engine/composition_tick.h"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <unistd.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

namespace freej_edit {
namespace {
[[noreturn]] void io_error(const char *operation) {
  throw Error("output_error","/output",std::string(operation)+": "+std::strerror(errno));
}
void checked(int status,const char *operation) {
  if (status>=0) return;
  char text[AV_ERROR_MAX_STRING_SIZE]; av_strerror(status,text,sizeof(text));
  throw Error("output_error","/output",std::string(operation)+": "+text);
}
void cancellation(const std::function<bool()> &cancelled) {
  if (cancelled && cancelled()) throw Error("interrupted","/output","render interrupted; previous destination preserved");
}
struct PublicationSignals {
  sigset_t previous{}, signals{};
  PublicationSignals() {
    sigemptyset(&signals); sigaddset(&signals,SIGINT); sigaddset(&signals,SIGTERM);
    if (sigprocmask(SIG_BLOCK,&signals,&previous)<0) io_error("protect output publication");
  }
  ~PublicationSignals() { sigprocmask(SIG_SETMASK,&previous,nullptr); }
  bool pending() const {
    sigset_t waiting{};
    if (sigpending(&waiting)<0) io_error("check output publication interruption");
    return sigismember(&waiting,SIGINT)==1 || sigismember(&waiting,SIGTERM)==1;
  }
};
struct PendingFile {
  std::filesystem::path final,temp;
  explicit PendingFile(std::filesystem::path destination) : final(std::move(destination)) {
    auto pattern=(final.parent_path()/("."+final.filename().string()+".freej-XXXXXX")).string();
    std::vector<char> name(pattern.begin(),pattern.end()); name.push_back(0);
    int fd=mkstemp(name.data());
    if (fd<0) io_error("create sibling temporary file");
    temp=name.data();
    if (::close(fd)<0) { auto saved=errno; ::unlink(temp.c_str()); errno=saved; io_error("close reserved temporary file"); }
  }
  ~PendingFile() { if (!temp.empty()) ::unlink(temp.c_str()); }
  void publish(const std::function<bool()> &cancelled) {
    int fd=::open(temp.c_str(),O_RDONLY|O_CLOEXEC);
    if (fd<0) io_error("open completed temporary file");
    if (::fsync(fd)<0) { auto saved=errno; ::close(fd); errno=saved; io_error("flush completed output"); }
    if (::close(fd)<0) io_error("close completed output");
    // Sync and close may block while a cancellation arrives. Admit publication
    // only after both finish. Signals received after this final decision are
    // deferred across rename: rename is the atomic publication point, and a
    // committed delivery cannot subsequently be reported as rolled back.
    PublicationSignals signals;
    cancellation(cancelled);
    if (signals.pending()) cancellation([] { return true; });
    if (::rename(temp.c_str(),final.c_str())<0) io_error("publish completed output");
    temp.clear();
  }
};
struct Output {
  AVFormatContext *context=nullptr;
  ~Output() {
    if (context) {
      if (context->pb) avio_closep(&context->pb);
      avformat_free_context(context);
    }
  }
};
template<typename T,void (*Release)(T **)>
struct Releaser { void operator()(T *value) const { Release(&value); } };
using Codec=std::unique_ptr<AVCodecContext,Releaser<AVCodecContext,avcodec_free_context>>;
using Frame=std::unique_ptr<AVFrame,Releaser<AVFrame,av_frame_free>>;
using Packet=std::unique_ptr<AVPacket,Releaser<AVPacket,av_packet_free>>;
using Scaler=std::unique_ptr<SwsContext,decltype(&sws_freeContext)>;

struct Encoder {
  Codec context;
  AVStream *stream=nullptr;
  Packet packet{av_packet_alloc()};
  std::map<std::int64_t,std::int64_t> durations;
  bool use_codec_timing=false;
  void write(AVFormatContext *output,AVFrame *frame) {
    if (frame && !use_codec_timing) durations.emplace(frame->pts,frame->duration);
    checked(avcodec_send_frame(context.get(),frame),frame ? "send frame" : "drain encoder");
    int status;
    while ((status=avcodec_receive_packet(context.get(),packet.get()))>=0) {
      // FFV1 can replace a clipped frame duration with nominal cadence.
      // Preserve the evaluator's interval independently of codec defaults.
      if (!use_codec_timing) {
        auto duration=durations.find(packet->pts);
        if (duration==durations.end()) throw Error("output_error","/output","encoder packet has no matching resolved interval");
        packet->duration=duration->second; durations.erase(duration);
      }
      av_packet_rescale_ts(packet.get(),context->time_base,stream->time_base);
      packet->stream_index=stream->index;
      checked(av_interleaved_write_frame(output,packet.get()),"write reference packet");
      av_packet_unref(packet.get());
    }
    if (status!=AVERROR(EAGAIN) && status!=AVERROR_EOF) checked(status,"receive reference packet");
    if (!frame && status!=AVERROR_EOF)
      throw Error("output_error","/output","reference encoder did not finish draining");
    if (!frame && !durations.empty()) throw Error("output_error","/output","reference encoder dropped a resolved interval");
  }
};
std::string text(const Json &value) { return std::get<std::string>(value.value); }
std::int64_t number(const Json &value) { return std::get<std::int64_t>(value.value); }

AVRational reference_clock(const Project &p) {
  auto den=(p.finish-p.begin).den;
  auto factor=den/std::gcd(den,p.cadence.num);
  if (p.cadence.num>std::numeric_limits<int>::max()/factor || p.cadence.den>std::numeric_limits<int>::max())
    throw Error("unavailable_capability","/cadence","reference encoder clock exceeds its supported rational precision");
  return {1,int(p.cadence.num*factor)};
}

std::filesystem::path destination(const Project &p,const std::filesystem::path &output) {
  if (output.empty() || output.filename().empty()) throw Error("invalid_request","/output","expected an output filename");
  std::error_code ec;
  auto final=std::filesystem::absolute(output);
  if (!std::filesystem::is_directory(final.parent_path(),ec))
    throw Error("output_error","/output","output parent directory does not exist");
  final=std::filesystem::canonical(final.parent_path())/final.filename();
  const auto status=std::filesystem::symlink_status(final,ec);
  if (std::filesystem::exists(status)) {
    if (!std::filesystem::is_regular_file(status))
      throw Error("invalid_request","/output","existing destination must be a regular file, without a symlink");
    if ((!p.source.path.empty() && std::filesystem::equivalent(final,p.source.path,ec)) ||
        std::filesystem::equivalent(final,p.project_path,ec))
      throw Error("invalid_request","/output","output must not replace the source asset or saved project");
    for (const auto &clip:p.clips) if (std::filesystem::equivalent(final,clip.source.path,ec))
      throw Error("invalid_request","/output","output must not replace a sequence source asset");
    for (const auto &subtitle:p.subtitles)
      if (std::filesystem::equivalent(final,p.project_path.parent_path()/subtitle.path,ec))
        throw Error("invalid_request","/output","output must not replace an attached SRT");
    for (const auto &cue:p.geometry_cues)
      if (cue.input && std::filesystem::equivalent(final,p.project_path.parent_path()/cue.path,ec))
        throw Error("invalid_request","/output","output must not replace a pinned geometry cue");
    for (const auto &layout:p.layouts) {
      if (layout.scene) for (const auto &input:layout.scene->inputs)
        if (std::filesystem::equivalent(final,input,ec))
          throw Error("invalid_request","/output","output must not replace a layout scene or its artwork");
      for (const auto &title:layout.titles) if (std::filesystem::equivalent(final,title.font,ec))
        throw Error("invalid_request","/output","output must not replace a pinned font asset");
      if (layout.subtitles && std::filesystem::equivalent(final,layout.subtitles->font,ec))
        throw Error("invalid_request","/output","output must not replace a pinned subtitle font");
    }
    for (const auto *effect:picture_effects(p)) if (std::get<std::string>(effect->descriptor.at("provider_id").value)=="frei0r.directory" &&
        std::filesystem::equivalent(final,std::get<std::string>(effect->descriptor.at("registration").value),ec))
      throw Error("invalid_request","/output","output must not replace an effect dependency");
  }
  return final;
}

class ProjectSource final : public freej_engine::CompositionSource {
public:
  ProjectSource(const Project &project,std::shared_ptr<const AudioData> audio,bool delivery_color)
    : project_(project),audio_(std::move(audio)),delivery_color_(delivery_color) {
    if (project_.audio_stream>=0) channels_=int(number(project_.source.streams[project_.audio_stream].at("channels")));
  }
  freej_engine::SourceSnapshot resolve(const freej_engine::CompositionRequest &request) override {
    auto frame=project_.resolve(request.frame);
    return {frame.source_index,frame.source_time,{}};
  }
  freej_engine::FrameLease prepare(const freej_engine::CompositionRequest &,
                                 const freej_engine::SourceSnapshot &snapshot) override {
    return produce(snapshot,{});
  }
  freej_engine::FrameLease prepare(const freej_engine::CompositionRequest &,
                                 const freej_engine::SourceSnapshot &snapshot,
                                 const freej_engine::Preparation &control) override {
    control.checkpoint();
    try {
      auto result=produce(snapshot,[&] { return control.cancelled(); });
      control.checkpoint(); return result;
    } catch (...) { control.checkpoint(); throw; }
  }
  void reset(const freej_engine::Preparation &control) override {
    control.checkpoint(); last_source_=-1; picture_={};
    audio_reader_.reset(); audio_block_={}; last_audio_end_=-1;
  }
  freej_engine::PreparedAudio audio(const freej_engine::CompositionRequest &request,
      const freej_engine::SourceSnapshot &,const freej_engine::Preparation &control) override {
    if (!channels_) return {};
    PlayProgress::Phase progress("preparing source audio window",project_.source.input_path(),project_.audio_stream);
    progress.work("audio blocks",std::nullopt);
    std::uint64_t blocks=0;
    freej_engine::PreparedAudio result;
    result.channels=channels_;
    auto count=request.end_sample-request.first_sample;
    if (count<0 || std::uint64_t(count)>64*1024*1024/sizeof(float)/channels_)
      throw Error("unavailable_capability","/audio","requested PCM window exceeds 64 MiB");
    result.samples.resize(std::size_t(count)*channels_,0.0f);
    const auto origin=ceiling((project_.begin-project_.audio_origin)*Rational(project_.sample_rate));
    if (!audio_) {
      if (!audio_reader_ || request.first_sample<last_audio_end_) {
        audio_reader_=std::make_unique<AudioStreamReader>(project_.source.input_path(),project_.audio_stream,
            project_.begin,project_.finish,0,nullptr,[&] { control.checkpoint(); });
        audio_block_={};
      }
      last_audio_end_=request.end_sample;
      for (;;) {
        control.checkpoint();
        if (audio_block_.samples.empty() && !audio_reader_->next(audio_block_,[&] { control.checkpoint(); })) break;
        progress.update(++blocks);
        const auto &block=audio_block_;
        if (block.channels!=channels_ || block.sample_rate!=project_.sample_rate)
          throw Error("unavailable_capability","/audio","source PCM geometry changed during extraction");
        const auto first=ceiling((block.begin-project_.audio_origin)*Rational(project_.sample_rate))-origin;
        if (request.end_sample<=first) break;
        const auto begin=std::max(request.first_sample,first),end=std::min(request.end_sample,first+block.count());
        if (begin<end) std::copy(block.samples.begin()+(begin-first)*channels_,block.samples.begin()+(end-first)*channels_,
            result.samples.begin()+(begin-request.first_sample)*channels_);
        if (request.end_sample<first+block.count()) break;
        audio_block_={};
      }
      return result;
    }
    for (const auto &block:audio_->blocks) {
      control.checkpoint();
      progress.update(++blocks);
      if (block.channels!=channels_ || block.sample_rate!=project_.sample_rate)
        throw Error("unavailable_capability","/audio","source PCM geometry changed during extraction");
      auto first=ceiling((block.begin-project_.audio_origin)*Rational(project_.sample_rate))-origin;
      auto begin=std::max(request.first_sample,first),end=std::min(request.end_sample,first+block.count());
      if (begin<end) std::copy(block.samples.begin()+(begin-first)*channels_,block.samples.begin()+(end-first)*channels_,
          result.samples.begin()+(begin-request.first_sample)*channels_);
      if (request.end_sample<=first) break;
    }
    return result;
  }
private:
  freej_engine::FrameLease produce(const freej_engine::SourceSnapshot &snapshot,
                                 const std::function<bool()> &cancelled) {
    if (snapshot.frame!=last_source_) {
      picture_=read_picture(project_.source.path,project_.video_stream,project_.frames,snapshot.frame,false,cancelled,delivery_color_);
      last_source_=snapshot.frame;
    }
    if (picture_.width!=project_.width || picture_.height!=project_.height)
      throw Error("unavailable_capability","/canvas","source dimensions changed during extraction");
    auto result=std::make_shared<freej_engine::Frame>();
    result->layout={unsigned(picture_.width),unsigned(picture_.height),std::size_t(picture_.width)*4,
                   freej_engine::FrameFormat::rgba32};
    result->pixels.resize(std::size_t(picture_.width)*picture_.height);
    PlayProgress::Phase progress("packing picture",project_.source.input_path(),project_.video_stream);
    progress.work("pixels",result->pixels.size());
    for (std::size_t i=0;i<result->pixels.size();++i) {
      result->pixels[i]=0xff000000u|(std::uint32_t(picture_.rgb[i*3])<<16)|
          (std::uint32_t(picture_.rgb[i*3+1])<<8)|picture_.rgb[i*3+2];
      if ((i+1)%65536==0 || i+1==result->pixels.size()) progress.update(i+1);
    }
    return result;
  }
  const Project &project_;
  std::int64_t last_source_=-1;
  VideoPicture picture_;
  std::shared_ptr<const AudioData> audio_;
  std::unique_ptr<AudioStreamReader> audio_reader_;
  AudioBlock audio_block_;
  std::int64_t last_audio_end_=-1;
  bool delivery_color_;
  int channels_=0;
};

static_assert(std::atomic<std::sig_atomic_t>::is_always_lock_free);
std::atomic<std::sig_atomic_t> interrupted{0};
void interrupt(int) { interrupted.store(1,std::memory_order_relaxed); }
struct Signals {
  struct sigaction old_int{},old_term{};
  Signals() {
    interrupted.store(0,std::memory_order_relaxed);
    struct sigaction action{}; action.sa_handler=interrupt; sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT,&action,&old_int)<0) io_error("install interrupt handler");
    if (sigaction(SIGTERM,&action,&old_term)<0) { sigaction(SIGINT,&old_int,nullptr); io_error("install termination handler"); }
  }
  ~Signals() { sigaction(SIGINT,&old_int,nullptr); sigaction(SIGTERM,&old_term,nullptr); }
};
}

std::shared_ptr<freej_engine::CompositionSource> project_source(const Project &project) {
  return delivery_source(project,false);
}
std::shared_ptr<freej_engine::CompositionSource> review_picture_source(const Project &project,const SequenceLayout &layout,
    bool transparent) {
  return effect_source(project,title_source(project,layout,pre_title_effect_source(project,
      sequence_source(project,layout,false,false,transparent),layout.width,layout.height),transparent),
      layout.width,layout.height);
}
namespace {
std::shared_ptr<freej_engine::CompositionSource> source_with_audio(const Project &project,
    std::shared_ptr<const AudioData> audio,bool delivery_color) {
  if (project.sequence) {
    const auto &layout=project.layout();
    return effect_source(project,title_source(project,layout,pre_title_effect_source(project,
        sequence_source(project,layout,delivery_color),layout.width,layout.height)),layout.width,layout.height);
  }
  return effect_source(project,std::make_shared<ProjectSource>(project,std::move(audio),delivery_color));
}
}
std::shared_ptr<freej_engine::CompositionSource> delivery_source(const Project &project,bool delivery_color) {
  return source_with_audio(project,nullptr,delivery_color);
}
std::shared_ptr<freej_engine::CompositionSource> project_source(const Project &project,std::shared_ptr<const AudioData> audio) {
  return source_with_audio(project,std::move(audio),false);
}

std::size_t delivery_pixel(const DeliveryVideo &video,int x,int y) {
  switch (video.rotation) {
    case 90: return std::size_t(x)*video.height+video.height-1-y;
    case 180: return std::size_t(video.height-1-y)*video.width+video.width-1-x;
    case 270: return std::size_t(video.width-1-x)*video.height+y;
    default: return std::size_t(y)*video.width+x;
  }
}
static Json encode_range(const Project &p,const std::filesystem::path &output,std::int64_t first,std::int64_t end,
                         const std::function<bool()> &cancelled,DeliveryPreset preset,bool bind_identity) {
  if (first<0 || end<=first || p.output_count()<end)
    throw Error("invalid_request","/frames","render interval is outside the project");
  const auto initial=p.request(first),last=p.request(end-1);
  const bool webm=preset==DeliveryPreset::webm_sdr;
  const auto settings=validate_delivery(p,preset);
  const auto *video_codec=avcodec_find_encoder_by_name(webm ? "libvpx-vp9" : "ffv1");
  const auto *audio_codec=avcodec_find_encoder_by_name(webm ? "libopus" : "pcm_f32le");
  const char *format_name=webm ? "webm" : "matroska";
  auto final=destination(p,output);
  auto primaries=settings.primaries;
  auto transfer=settings.transfer;
  if (p.video_stream>=0) {
    const auto &source=p.source.streams[p.video_stream];
    if (!p.sequence && (number(source.at("width"))!=p.width || number(source.at("height"))!=p.height))
      throw Error("unavailable_capability","/canvas","reference extraction requires the source dimensions");
    const auto &aspect=source.at("sample_aspect");
    if (!webm && !p.sequence && ((number(aspect.at("num"))>0 && number(aspect.at("num"))!=number(aspect.at("den"))) ||
        (!source.at("rotation_degrees").null() && std::get<double>(source.at("rotation_degrees").value)!=0)))
      throw Error("unavailable_capability","/canvas","reference extraction requires square pixels without rotation");
    auto format=av_get_pix_fmt(text(source.at("pixel_format")).c_str());
    const auto *description=av_pix_fmt_desc_get(format);
    if (!description || description->comp[0].depth>8 ||
        text(source.at("color").at("transfer"))=="smpte2084" || text(source.at("color").at("transfer"))=="arib-std-b67")
      throw Error("unavailable_capability","/assets/0/path","reference extraction supports 8-bit SDR sources");
    primaries=static_cast<AVColorPrimaries>(av_color_primaries_from_name(text(source.at("color").at("primaries")).c_str()));
    transfer=static_cast<AVColorTransferCharacteristic>(av_color_transfer_from_name(text(source.at("color").at("transfer")).c_str()));
    if (int(primaries)<0) primaries=AVCOL_PRI_UNSPECIFIED;
    if (int(transfer)<0) transfer=AVCOL_TRC_UNSPECIFIED;
  }
  const AVRational clock=reference_clock(p);
  if ((last.end-last.begin)<Rational(1,1000))
    throw Error("unavailable_capability","/clips/0/range","final picture interval is shorter than the Matroska timestamp precision");
  AudioData audio;
  const int channels=delivery_channels(p);
  const bool has_audio=channels>0;
  if (has_audio && p.sample_at(p.finish-p.begin)==0)
    throw Error("unavailable_capability","/audio","expected a nonempty sample interval");
  if (p.audio_stream>=0) {
    const auto &stream=p.source.streams[p.audio_stream];
    if (number(stream.at("sample_rate"))!=p.sample_rate)
      throw Error("unavailable_capability","/audio/sample_rate","reference extraction currently requires the source sample rate");
    if (channels<1 || channels>8)
      throw Error("unavailable_capability","/audio","reference extraction requires 1..8 channels and a nonempty sample interval");
  }
  cancellation(cancelled);
  PendingFile pending(final);
  Output mux;
  checked(avformat_alloc_output_context2(&mux.context,nullptr,format_name,pending.temp.c_str()),"allocate delivery muxer");
  if (!mux.context) throw std::bad_alloc();
  mux.context->flags|=AVFMT_FLAG_BITEXACT;
  Json identity;
  if (bind_identity) {
    identity=delivery_identity(p);
    checked(av_dict_set(&mux.context->metadata,"FREEJ_DELIVERY_PRESET",delivery_name(preset),0),"tag delivery preset");
    checked(av_dict_set(&mux.context->metadata,"FREEJ_DELIVERY_IDENTITY",identity_digest(identity).c_str(),0),"tag delivery identity");
    checked(av_dict_set(&mux.context->metadata,"FREEJ_DELIVERY_IDENTITY_VERSION","2",0),"tag delivery identity version");
    checked(av_dict_set(&mux.context->metadata,"FREEJ_DELIVERY_VIEW",p.picture_view().dump().c_str(),0),"tag delivery view");
  }
  Encoder video;
  video.context.reset(avcodec_alloc_context3(video_codec));
  if (!video.context || !video.packet) throw std::bad_alloc();
  video.stream=avformat_new_stream(mux.context,nullptr);
  if (!video.stream) throw std::bad_alloc();
  auto *vc=video.context.get();
  vc->width=settings.width; vc->height=settings.height; vc->pix_fmt=webm ? AV_PIX_FMT_YUV420P : AV_PIX_FMT_BGR0;
  vc->time_base=clock; vc->framerate={int(p.cadence.num),int(p.cadence.den)};
  vc->sample_aspect_ratio={int(settings.sample_aspect.num),int(settings.sample_aspect.den)};
  vc->color_range=webm ? AVCOL_RANGE_MPEG : AVCOL_RANGE_JPEG;
  vc->colorspace=webm ? AVCOL_SPC_BT709 : AVCOL_SPC_RGB;
  vc->color_primaries=primaries;
  vc->color_trc=transfer;
  vc->thread_count=1; vc->flags|=AV_CODEC_FLAG_BITEXACT;
  if (webm) {
    vc->color_primaries=settings.primaries; vc->color_trc=settings.transfer;
    vc->gop_size=120; vc->bit_rate=0;
    checked(av_opt_set_int(vc->priv_data,"crf",20,0),"set VP9 quality");
    checked(av_opt_set_int(vc->priv_data,"lag-in-frames",0,0),"disable VP9 lookahead");
    checked(av_opt_set_int(vc->priv_data,"auto-alt-ref",0,0),"disable VP9 alternate references");
    checked(av_opt_set_int(vc->priv_data,"cpu-used",4,0),"set VP9 speed");
  } else vc->level=3;
  if (mux.context->oformat->flags&AVFMT_GLOBALHEADER) vc->flags|=AV_CODEC_FLAG_GLOBAL_HEADER;
  checked(avcodec_open2(vc,video_codec,nullptr),"open delivery video encoder");
  video.stream->time_base=vc->time_base; video.stream->avg_frame_rate=vc->framerate;
  if (webm) video.stream->sample_aspect_ratio=vc->sample_aspect_ratio;
  checked(avcodec_parameters_from_context(video.stream->codecpar,vc),"copy video encoder parameters");
  Encoder sound;
  if (has_audio) {
    sound.context.reset(avcodec_alloc_context3(audio_codec));
    if (!sound.context || !sound.packet) throw std::bad_alloc();
    sound.stream=avformat_new_stream(mux.context,nullptr);
    if (!sound.stream) throw std::bad_alloc();
    auto *ac=sound.context.get();
    ac->time_base={1,p.sample_rate}; ac->sample_rate=p.sample_rate; ac->sample_fmt=AV_SAMPLE_FMT_FLT;
    av_channel_layout_default(&ac->ch_layout,channels);
    if (webm) {
      ac->bit_rate=channels==1 ? 96000 : 160000;
      checked(av_opt_set(ac->priv_data,"application","audio",0),"set Opus application");
      checked(av_opt_set(ac->priv_data,"frame_duration","20",0),"set Opus packet duration");
      sound.use_codec_timing=true;
    }
    ac->flags|=AV_CODEC_FLAG_BITEXACT;
    if (mux.context->oformat->flags&AVFMT_GLOBALHEADER) ac->flags|=AV_CODEC_FLAG_GLOBAL_HEADER;
    checked(avcodec_open2(ac,audio_codec,nullptr),"open delivery audio encoder");
    if (webm && (ac->frame_size!=960 || ac->initial_padding!=312))
      throw Error("unavailable_capability","/audio/encoder_delay","libopus does not supply the preset's 960-sample packets and 312-sample lookahead");
    sound.stream->time_base=ac->time_base;
    checked(avcodec_parameters_from_context(sound.stream->codecpar,ac),"copy PCM parameters");
  }
  checked(avio_open(&mux.context->pb,pending.temp.c_str(),AVIO_FLAG_WRITE),"open reference temporary output");
  checked(avformat_write_header(mux.context,nullptr),"write reference header");
  Frame frame(av_frame_alloc());
  if (!frame) throw std::bad_alloc();
  frame->format=vc->pix_fmt; frame->width=vc->width; frame->height=vc->height;
  frame->color_range=vc->color_range; frame->colorspace=vc->colorspace;
  frame->color_primaries=vc->color_primaries; frame->color_trc=vc->color_trc;
  frame->sample_aspect_ratio=vc->sample_aspect_ratio; frame->chroma_location=vc->chroma_sample_location;
  checked(av_frame_get_buffer(frame.get(),32),"allocate reference picture");
  Frame rgb;
  Scaler scaler(nullptr,sws_freeContext);
  if (webm) {
    rgb.reset(av_frame_alloc());
    if (!rgb) throw std::bad_alloc();
    rgb->format=AV_PIX_FMT_BGR0; rgb->width=vc->width; rgb->height=vc->height;
    checked(av_frame_get_buffer(rgb.get(),32),"allocate RGB staging picture");
    scaler.reset(sws_getContext(vc->width,vc->height,AV_PIX_FMT_BGR0,vc->width,vc->height,vc->pix_fmt,
        SWS_BICUBIC|SWS_BITEXACT,nullptr,nullptr,nullptr));
    if (!scaler) throw Error("unavailable_capability","/video/color","cannot convert RGB to VP9 pixel format");
    const auto *matrix=sws_getCoefficients(SWS_CS_ITU709);
    checked(sws_setColorspaceDetails(scaler.get(),matrix,1,matrix,0,0,1<<16,1<<16),"configure limited-range BT.709");
  }
  Frame pcm(av_frame_alloc());
  if (!pcm) throw std::bad_alloc();
  std::int64_t next_sample=initial.first_sample;
  std::int64_t written_samples=0;
  std::vector<float> pending_audio;
  const int packet_samples=webm && has_audio ? sound.context->frame_size : 4096;
  auto write_pcm=[&](const float *samples,int count) {
    pcm->format=AV_SAMPLE_FMT_FLT; pcm->sample_rate=p.sample_rate;
    checked(av_channel_layout_copy(&pcm->ch_layout,&sound.context->ch_layout),"copy channel layout");
    pcm->nb_samples=count;
    checked(av_frame_get_buffer(pcm.get(),0),"allocate PCM");
    std::copy_n(samples,std::size_t(count)*channels,reinterpret_cast<float *>(pcm->data[0]));
    pcm->pts=written_samples; pcm->duration=count;
    sound.write(mux.context,pcm.get());
    written_samples+=count; av_frame_unref(pcm.get());
  };
  auto emit_audio=[&](const freej_engine::CompletedComposition &tick) {
    if (!sound.context) return;
    if (next_sample!=tick.request.first_sample || tick.audio.channels!=channels)
      throw Error("output_error","/audio","completed composition has a discontinuous PCM span");
    const auto target=tick.request.end_sample;
    while (next_sample<target) {
      cancellation(cancelled);
      const auto *samples=tick.audio.samples.data()+(next_sample-tick.request.first_sample)*channels;
      const int count=int(std::min<std::int64_t>(packet_samples-pending_audio.size()/channels,target-next_sample));
      if (webm) {
        pending_audio.insert(pending_audio.end(),samples,samples+std::size_t(count)*channels);
        if (pending_audio.size()==std::size_t(packet_samples)*channels) {
          write_pcm(pending_audio.data(),packet_samples);
          pending_audio.clear();
        }
      } else write_pcm(samples,count);
      next_sample+=count;
    }
  };
  freej_engine::CompositionOptions scheduling;
  scheduling.workers=4; scheduling.interrupted=cancelled;
  scheduling.request_at=[&](std::int64_t n,const auto &r) { return p.request(n,r.epoch); };
  cancellation(cancelled);
  if (p.audio_stream>=0) audio=read_audio(p.source.path,p.audio_stream,p.begin,p.finish);
  freej_engine::CompositionClock composition({source_with_audio(p,std::make_shared<const AudioData>(std::move(audio)),webm)},
      {{unsigned(p.width),unsigned(p.height),{0}}},scheduling);
  for (std::int64_t n=first;n<end;++n) {
    cancellation(cancelled);
    freej_engine::CompositionLease completed;
    try { completed=composition.evaluate(p.request(n)); }
    catch (const freej_engine::CompositionFailure &failure) {
      throw Error(failure.code==freej_engine::CompositionError::cancelled ? "interrupted" : "output_error","/output",failure.what());
    }
    const auto &tick=completed->request;
    const auto &picture=*completed->views.front();
    cancellation(cancelled);
    checked(av_frame_make_writable(frame.get()),"prepare reference picture");
    auto *pixels=webm ? rgb.get() : frame.get();
    for (int y=0;y<settings.height;++y) for (int x=0;x<settings.width;++x) {
      auto *out=pixels->data[0]+y*pixels->linesize[0]+x*4;
      auto in=picture.pixels[delivery_pixel(settings,x,y)];
      out[0]=in&255; out[1]=(in>>8)&255; out[2]=(in>>16)&255; out[3]=0;
    }
    if (webm && sws_scale(scaler.get(),rgb->data,rgb->linesize,0,rgb->height,frame->data,frame->linesize)!=vc->height)
      throw Error("output_error","/video/color","RGB conversion did not produce the complete delivery picture");
    auto pts=(tick.begin-initial.begin)*Rational(clock.den),duration=(tick.end-tick.begin)*Rational(clock.den);
    if (pts.den!=1 || duration.den!=1) throw Error("unavailable_capability","/cadence","encoder clock cannot represent this output interval");
    frame->pts=pts.num; frame->duration=duration.num;
    video.write(mux.context,frame.get());
    emit_audio(*completed);
  }
  video.write(mux.context,nullptr);
  if (sound.context) {
    if (next_sample!=last.end_sample) throw Error("output_error","/audio","composition omitted final PCM samples");
    if (!pending_audio.empty()) write_pcm(pending_audio.data(),int(pending_audio.size()/channels));
    sound.write(mux.context,nullptr);
  }
  cancellation(cancelled);
  checked(av_write_trailer(mux.context),"drain reference muxer");
  checked(avio_closep(&mux.context->pb),"close reference output");
  if (bind_identity) {
    check_delivery_inputs(p);
    if (identity_digest(delivery_identity(p))!=identity_digest(identity))
      throw Error("media_error","/layout","layout inputs changed during delivery; destination preserved");
  }
  else {
    // Clip previews can use a temporary in-memory proposal document.
    if (!p.source.path.empty() && digest_file(p.source.path)!=p.source.digest)
      throw Error("media_error","/assets/0/path","source changed during extraction; destination preserved");
    for (const auto &clip:p.clips) if (digest_file(clip.source.path)!=clip.source.digest)
      throw Error("media_error","/assets","sequence source changed during extraction; destination preserved");
    check_geometry_cue_inputs(p);
  }
  cancellation(cancelled);
  Json result=Json::Object{{"ok",true},{"version",p.sequence ? 2 : 1},{"output",final.string()},
      {"scheduler","timeline"},
      {"container",format_name},{"video_codec",webm ? "vp9" : "ffv1"},{"pixel_format",webm ? "yuv420p" : "bgr0"},
      {"audio_codec",has_audio ? Json(webm ? "opus" : "pcm_f32le") : Json()},
      {"frames",end-first},{"samples",has_audio ? Json(last.end_sample-initial.first_sample) : Json(0)},
      {"first_frame",first},{"end_frame",end},{"first_sample",initial.first_sample},{"end_sample",last.end_sample},
      {"duration",(last.end-initial.begin).json()},{"timestamp_quantum",Rational(1,1000).json()},
      {"source_sha256",p.source.path.empty() ? Json() : Json(p.source.digest)},{"view",p.picture_view()}};
  if (p.sequence) std::get<Json::Object>(result.value)["sources"]=sequence_report(p).at("resolved").at("sources");
  if (bind_identity) {
    auto &fields=std::get<Json::Object>(result.value);
    fields["preset"]=delivery_name(preset);
    fields["identity"]=std::move(identity);
  }
  cancellation(cancelled);
  pending.publish(cancelled);
  return result;
}

Json render(const Project &p,const std::filesystem::path &output,const std::function<bool()> &cancelled) {
  return encode_range(p,output,0,p.output_count(),cancelled,DeliveryPreset::reference,true);
}
Json render_range(const Project &p,const std::filesystem::path &output,std::int64_t first,std::int64_t end,
                  const std::function<bool()> &cancelled) {
  return encode_range(p,output,first,end,cancelled,DeliveryPreset::reference,false);
}
Json render_command(const Project &project,const std::filesystem::path &output) {
  return render_command(project,output,DeliveryPreset::reference);
}
Json render_command(const Project &project,const std::filesystem::path &output,DeliveryPreset preset) {
  Signals signals;
  return encode_range(project,output,0,project.output_count(),
      []{ return interrupted.load(std::memory_order_relaxed)!=0; },preset,true);
}
Json preview_command(const Project &project,const std::filesystem::path &output,const std::string &cut,std::int64_t context) {
  Signals signals;
  return preview(project,output,cut,context,[]{ return interrupted.load(std::memory_order_relaxed)!=0; });
}
Json preview_edge_command(const Project &project,const std::filesystem::path &output,const std::string &cut,
                          std::int64_t context,const std::string &edge) {
  Signals signals;
  return preview_edge(project,output,cut,context,[]{ return interrupted.load(std::memory_order_relaxed)!=0; },edge);
}
}
